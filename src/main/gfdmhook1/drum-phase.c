#include <windows.h>

#include <limits.h>
#include <string.h>

#include "gfdmhook1/drum.h"
#include "gfdmhook1/drum-phase.h"
#include "gfdmhook1/timing.h"
#include "hook/table.h"
#include "util/log.h"

/* V4-V8 x86 game.dll, manual DM candidate loop only. Official IDA shows
   one call to libsystem!sys_debug_get_user_offset per candidate, before
   the nearest-note selection. The earlier MOVZX/AND/MOV stores the lane
   on the caller's stack. No game instructions or offset data are changed. */
struct drum_site {
    DWORD timestamp, size, checksum;
    DWORD lane_rva, call_rva, import_rva;
    unsigned int layout;
};

static const struct drum_site drum_sites[] = {
    {0x47283547, 0x559000, 0x10a3d6, 0x3a225, 0x3a28f, 0xb2db0, 0},
    {0x491aba4b, 0x602000, 0x13f512, 0x465e8, 0x4665e, 0xd0e24, 1},
    {0x4a27507a, 0x695000, 0x1705bd, 0x48ec8, 0x48f3e, 0xdee18, 1},
    {0x4bb181d9, 0x6a9000, 0x12a402, 0x438f0, 0x4394c, 0xc9dfc, 2},
    {0x4d92e92d, 0x6f1000, 0x127afb, 0x44093, 0x440ef, 0xc9de0, 2},
};

static const uint8_t lane_store[][11] = {
    {0x0f,0xb6,0x47,0x04,0x83,0xe0,0x0f,0x89,0x44,0x24,0x14},
    {0x0f,0xb6,0x4f,0x04,0x83,0xe1,0x0f,0x89,0x4c,0x24,0x1c},
    {0x0f,0xb6,0x55,0x04,0x83,0xe2,0x0f,0x89,0x54,0x24,0x20},
};

struct drum_phase {
    uint32_t active;
    int shift[6];
};

/* Only bank 0 on the game thread publishes a snapshot. The faster JAMMA
   worker may observe another press immediately afterwards. */
static __thread struct drum_phase phase;
static __thread unsigned int seen, histogram[5], frames;
static int (__cdecl *native_offset)(void);
static const uint8_t *manual_return;
static unsigned int lane_offset;
static uint64_t clock_hz;

static void drum_publish(struct drum_phase *frame,
                         const struct gfdm_drum_latch *pads,
                         uint32_t previous, uint64_t now, uint64_t freq)
{
    /* Native order: HH, snare, bass, high tom, low tom, cymbal.
       Mapper/latch order: HH, snare, high tom, low tom, cymbal, bass. */
    static const unsigned int source[] = {0, 1, 5, 2, 3, 4};
    uint32_t rises = pads->reported & ~previous;
    frame->active = 0;
    if (!rises || !freq) return;

    for (unsigned int lane = 0; lane < 6; ++lane) {
        unsigned int i = source[lane];
        if (!(rises & gfdm_drum_bits[i])) continue;
        uint64_t age = now - pads->pressed_at[i];
        if (age > freq / 20) continue;
        /* Five 300 Hz ticks per nominal 60 Hz input read. Center on the
           middle bin to retain the existing calibration on average. Do
           not extrapolate an entire missed frame on a late retrigger. */
        unsigned int bin = (unsigned int)(age * 300 / freq);
        frame->shift[lane] = (bin < 5 ? (int)bin : 4) - 2;
        frame->active |= 1u << lane;
    }
}

void gfdm_drum_phase_capture(const struct gfdm_drum_latch *pads,
                             uint32_t previous, uint64_t now)
{
    if (!clock_hz) return;
    drum_publish(&phase, pads, previous, now, clock_hz);
    seen = 0;
}

void gfdm_drum_phase_end(bool stats)
{
    if (!clock_hz) return;
    phase.active = 0;
    if (stats && ++frames == 300) {
        log_info("GFDM DM manual candidate lanes, -2..+2 ticks: %u %u %u %u %u",
                 histogram[0], histogram[1], histogram[2], histogram[3], histogram[4]);
        memset(histogram, 0, sizeof(histogram));
        frames = 0;
    }
}

static int drum_adjust(int original, unsigned int lane)
{
    if (lane >= 6 || !(phase.active & (1u << lane))) return original;
    int shift = phase.shift[lane];
    if (!(seen & (1u << lane))) {
        ++histogram[shift + 2];
        seen |= 1u << lane;
    }
    /* delta = note - frame_clock - offset. An earlier press needs a
       larger delta. Every candidate for this lane gets the same shift. */
    if ((shift > 0 && original < INT_MIN + shift) ||
        (shift < 0 && original > INT_MAX + shift))
        return original;
    return original - shift;
}

#if defined(__i386__)
static __attribute__((noinline)) int __cdecl drum_user_offset(void)
{
    int original = native_offset();
    if (!phase.active || __builtin_return_address(0) != manual_return)
        return original;

    /* PE32 cdecl, no arguments: skip saved EBP and the return address to
       obtain the game's ESP before CALL. The verified lane store above
       supplies its byte offset. Read only on the exact manual call site. */
    const uint8_t *caller = (const uint8_t *)__builtin_frame_address(0) + 8;
    unsigned int lane;
    memcpy(&lane, caller + lane_offset, sizeof(lane));
    return drum_adjust(original, lane);
}

static bool drum_matches(const uint8_t *base, const struct drum_site *site)
{
    const IMAGE_DOS_HEADER *dos = (const void *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        dos->e_lfanew > 4096 - (LONG)sizeof(IMAGE_NT_HEADERS32)) return false;
    const IMAGE_NT_HEADERS32 *nt = (const void *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        nt->FileHeader.TimeDateStamp != site->timestamp ||
        nt->OptionalHeader.SizeOfImage != site->size ||
        nt->OptionalHeader.CheckSum != site->checksum) return false;

    const uint8_t *call = base + site->call_rva;
    uint32_t operand;
    memcpy(&operand, call + 2, sizeof(operand));
    static const uint8_t delta[][11] = {
        {0x8b,0xf5,0x2b,0xb4,0x24,0xa4,0,0,0,0x2b,0xf0},
        {0x8b,0xf5,0x2b,0xb4,0x24,0x9c,0,0,0,0x2b,0xf0},
        {0x8b,0xfe,0x2b,0xbc,0x24,0x9c,0,0,0,0x2b,0xf8},
    };
    return !memcmp(base + site->lane_rva, lane_store[site->layout], 11) &&
           call[0] == 0xff && call[1] == 0x15 &&
           operand == (uintptr_t)(base + site->import_rva) &&
           !memcmp(call + (site->layout == 2 ? 6 : 12), delta[site->layout], 11);
}
#endif

void gfdm_drum_phase_apply(unsigned int version)
{
#if defined(__i386__)
    static bool warned;
    static const char name[] = "sys_debug_get_user_offset";
    HMODULE game = GetModuleHandleA("game.dll");
    HMODULE system = GetModuleHandleA("libsystem.dll");
    if (!game || !system || version < 4 || version > 8) return;

    const struct drum_site *site = &drum_sites[version - 4];
    const uint8_t *base = (const uint8_t *)game;
    const uint8_t *ret = base + site->call_rva + 6;
    if (manual_return == ret &&
        *(void *const *)(base + site->import_rva) == (void *)drum_user_offset)
        return;
    void *original = (void *)GetProcAddress(system, name);
    if (original && drum_matches(base, site) &&
        *(void *const *)(base + site->import_rva) == original) {
        const struct hook_symbol symbol = {.name = name, .patch = drum_user_offset};
        native_offset = original;
        manual_return = ret;
        lane_offset = lane_store[site->layout][10];
        clock_hz = gfdm_timing_frequency();
        hook_table_apply(game, "libsystem.dll", &symbol, 1);
        if (*(void *const *)(base + site->import_rva) == (void *)drum_user_offset) {
            log_info("GFDM V%u DM subframe timing active (manual hits only)", version);
            return;
        }
        clock_hz = 0;
        manual_return = NULL;
    }
    if (!warned) {
        log_warning("GFDM DM subframe timing inactive: unrecognized game or import");
        warned = true;
    }
#else
    (void)version;
#endif
}

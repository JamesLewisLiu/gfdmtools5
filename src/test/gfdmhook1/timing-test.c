#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <windows.h>

#include "gfdmhook1/drum.h"
#include "util/log.h"

#undef log_info
#define log_info(...) printf(__VA_ARGS__)
#include "gfdmhook1/timing.c"
#undef log_warning
#define log_warning(...) printf(__VA_ARGS__)
#include "gfdmhook1/drum-phase.c"

static void check_deadlines(uint64_t freq, float fps)
{
    struct frame_clock clock;
    uint64_t start = UINT64_C(1) << 48;

    frame_init(&clock, freq, fps);
    frame_advance(&clock, start);
    for (unsigned int i = 1; i <= 100000; i++) {
        double error = (double) (clock.next - start) - i * (double) freq / fps;
        assert(error >= -1.001 && error <= 0.001);
        /* An occasional 0.3 ms late wake must not shift the whole song. */
        frame_advance(&clock, clock.next + (i % 3 == 0 ? freq * 3 / 10000 : 0));
    }

    uint64_t late = clock.next + freq * 2;
    frame_advance(&clock, late);
    assert(clock.next == late + clock.period);
    late = clock.next + clock.tolerance + 1;
    frame_advance(&clock, late);
    assert(clock.next == late + clock.period);
}

static void check_pads(void)
{
    const uint32_t pads = 0x455400;
    const uint32_t other = ~pads;
    struct gfdm_drum_latch latch = {0};

    assert(gfdm_drum_input(pads, 0) == 0xBE0);
    assert(gfdm_drum_input(pads, 1) == 0);
    /* Nothing else latches, including START, menu, credit and debug. */
    assert(gfdm_drum_sample(&latch, other, false, 0, 50) == other);
    assert(gfdm_drum_sample(&latch, 0, true, 1, 50) == 0);

    /* A short chord between two reads, observed by the asynchronous
       worker. History, debug and bank 1 must not drain it. */
    assert(gfdm_drum_sample(&latch, pads, false, 2, 50) == pads);
    assert(!gfdm_drum_sample(&latch, 0, false, 5, 50));
    assert(!gfdm_drum_sample(&latch, 0, false, 8, 50));
    assert(gfdm_drum_sample(&latch, other, true, 17, 50) == UINT32_MAX);
    assert(!gfdm_drum_sample(&latch, 0, true, 33, 50));

    /* Long presses stay high. Only the retriggered pad needs a low. */
    for (int i = 0; i < 100; i++)
        assert(gfdm_drum_sample(&latch, pads, true, 50 + 17 * i, 50) == pads);
    uint32_t snare = 1u << 12;
    gfdm_drum_sample(&latch, pads ^ snare, false, 1740, 50);
    gfdm_drum_sample(&latch, pads, false, 1742, 50);
    assert(gfdm_drum_sample(&latch, pads, true, 1750, 50) == (pads ^ snare));
    assert(gfdm_drum_sample(&latch, pads ^ snare, true, 1767, 50) == pads);
    assert(!gfdm_drum_sample(&latch, 0, true, 1783, 50));

    /* No backlog after stalls. Expiry is per pad, with held levels intact. */
    gfdm_drum_sample(&latch, pads, false, 2000, 50);
    gfdm_drum_sample(&latch, 0, false, 2002, 50);
    gfdm_drum_sample(&latch, snare, false, 2055, 50);
    assert(gfdm_drum_sample(&latch, 0, true, 2060, 50) == snare);
    assert(!gfdm_drum_sample(&latch, 0, true, 2077, 50));
    for (unsigned int i = 0; i < 10; i++) {
        gfdm_drum_sample(&latch, pads, false, 2100 + i * 2, 50);
        gfdm_drum_sample(&latch, 0, false, 2101 + i * 2, 50);
    }
    assert(gfdm_drum_sample(&latch, 0, true, 2120, 50) == pads);
    assert(!gfdm_drum_sample(&latch, 0, true, 2137, 50));
    assert(!gfdm_drum_sample(&latch, 0, true, 2154, 50));
}

static void check_stream(unsigned int width, bool skip)
{
    struct gfdm_drum_latch latch = {0};
    unsigned int before = 0, after = 0, previous = 0, raw_previous = 0;
    unsigned int frame_no = 0;
    for (unsigned int ms = 0; ms < 300 * 117; ms++) {
        uint32_t sample = ms % 117 < width ? (1u << 10) : 0;
        gfdm_drum_sample(&latch, sample, false, ms, 50);
        if (ms != (frame_no * 1000 + 30) / 60)
            continue;
        if (frame_no++ % 10 == 0 && skip)
            continue;
        uint32_t current = gfdm_drum_input(
            gfdm_drum_sample(&latch, sample, true, ms, 50), 0);
        uint32_t raw = gfdm_drum_input(sample, 0);
        before += (raw & ~raw_previous) != 0;
        after += (current & ~previous) != 0;
        previous = current;
        raw_previous = raw;
    }
    printf("%u ms, skip=%d: snapshot=%u latched=%u\n", width, skip, before, after);
    assert(after == 300);
    if (width < 16 || skip)
        assert(before < after);
    else
        assert(before == after);
}

#if defined(__i386__)
static int __cdecl fixture_offset(void)
{
    return 6;
}

/* Reproduce the three verified PE32 caller stack layouts without a game.
   Pass the expected return address to the production check and set only
   the candidate lane slot, with invalid lanes on either side. */
static __attribute__((noinline)) int invoke_offset(unsigned int slot, unsigned int lane)
{
    int result;
    const uint8_t **ret = &manual_return;
    int (__cdecl *target)(void) = drum_user_offset;
    __asm__ volatile (
        "subl $64, %%esp\n\t"
        "movl $-1, 20(%%esp)\n\t"
        "movl $-1, 28(%%esp)\n\t"
        "movl $-1, 32(%%esp)\n\t"
        "movl %[lane], (%%esp,%[slot])\n\t"
        "leal 1f, %%eax\n\t"
        "movl %%eax, (%%ecx)\n\t"
        "call *%%edx\n\t"
        "1: addl $64, %%esp"
        : "=&a"(result), "+c"(ret), "+d"(target)
        : [slot]"r"(slot), [lane]"r"(lane)
        : "memory", "cc");
    return result;
}
#endif

static void check_drum_phase(void)
{
    const uint32_t bits[] = {10, 12, 22, 14, 16, 18};
    const uint64_t base = UINT64_C(1) << 48;
    const uint64_t freq = 3000000;
    struct gfdm_drum_latch pads = {0};
    unsigned int checked = 0;

    clock_hz = freq;
#if defined(__i386__)
    native_offset = fixture_offset;
#endif
    for (int v = 4; v <= 8; v++) {
        unsigned int offset = v == 4 ? 20 : v <= 6 ? 28 : 32;
        lane_offset = lane_store[drum_sites[v-4].layout][10];
        assert(lane_offset == offset);
        for (unsigned int lane = 0; lane < 6; lane++) {
            for (unsigned int us = 0; us < 16667; us += 25) {
                pads = (struct gfdm_drum_latch){0};
                uint32_t key = 1u << bits[lane];
                gfdm_drum_sample(&pads, key, false, base, freq/20);
                uint64_t now = base + 3 * us;
                gfdm_drum_sample(&pads, key, true, now, freq/20);
                gfdm_drum_phase_capture(&pads, 0, now);
                int expected = 6 - ((int)(us * 3 / 10000) - 2);
                assert(drum_adjust(6, lane) == expected);
                assert(drum_adjust(6, (lane + 1) % 6) == 6);
                assert(drum_adjust(6, 6) == 6);
#if defined(__i386__)
                assert(invoke_offset(offset, lane) == expected);
                assert(invoke_offset(offset, lane) == expected);
                assert(invoke_offset(offset, (lane + 1) % 6) == 6);
                assert(invoke_offset(offset, UINT_MAX) == 6);
                assert(drum_user_offset() == 6); /* different return site */
#endif
                gfdm_drum_phase_capture(&pads, key, now + 50000);
                assert(!phase.active);
                checked++;
            }
        }
    }

    /* Two pads can arrive far apart during the same render interval.
       Another JAMMA read cannot change either lane's published adjustment. */
    pads = (struct gfdm_drum_latch){0};
    gfdm_drum_sample(&pads, 1u << 10, false, base, freq/20);
    gfdm_drum_sample(&pads, 0, false, base + 5000, freq/20);
    gfdm_drum_sample(&pads, 1u << 22, true, base + 49999, freq/20);
    gfdm_drum_phase_capture(&pads, 0, base + 49999);
    gfdm_drum_sample(&pads, 1u << 10, false, base + 50001, freq/20);
    assert(drum_adjust(6, 0) == 4 && drum_adjust(6, 2) == 8);
    assert(drum_adjust(6, 1) == 6 && drum_adjust(6, 5) == 6);
    assert(drum_adjust(INT_MIN, 0) == INT_MIN);
    assert(drum_adjust(INT_MAX, 2) == INT_MAX);
    gfdm_drum_phase_end(false);
    assert(!phase.active);
    drum_publish(&phase, &pads, 0, base + 210000, freq);
    assert(!phase.active);
    drum_publish(&phase, &pads, 0, base + 49999, 0);
    assert(!phase.active);
    printf("PASS: %u DM phase cases, caller sites, holds and chords\n", checked);
}

int main(void)
{
    struct frame_clock unlimited;
    frame_init(&unlimited, 10000000, 0.0f);
    assert(!unlimited.period);
    check_deadlines(3579545, 60.0f);
    check_deadlines(10000000, 60.0f);
    check_deadlines(10000000, 59.94f);
    check_deadlines(24000000, 144.0f);
    check_pads();
    check_drum_phase();
    check_stream(8, false);
    check_stream(8, true);
    check_stream(20, false);
    check_stream(20, true);
    gfdm_timing_init(60.0f, false);
    gfdm_timing_wait_input();
    gfdm_timing_wait_frame();
    gfdm_timing_wait_frame();
    gfdm_timing_fini();
    assert(!frame_timer && !input_timer);
    puts("\nPASS: frame deadlines, async input and DM rising edges");
    return 0;
}

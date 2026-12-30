/* Exercise the production JAMMA wait and mapper call order with an exact
   virtual QPC. No wall-clock latency assertions on shared CI runners. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <windows.h>

#include "gfdmhook1/drum.h"
#include "util/log.h"

static uint64_t now = 1000000, due, hint;
static unsigned int armed, reads, waits, sleeps;
static bool storm, fail_arm, fail_wait;
static HANDLE changed, timer;
static uint32_t level;
static struct gfdm_drum_latch pads;
static bool press_during_merge, contended;

static BOOL WINAPI counter(LARGE_INTEGER *ticks)
{
    ticks->QuadPart = now;
    return TRUE;
}

static BOOL WINAPI arm_timer(HANDLE h, const LARGE_INTEGER *when, LONG period,
                             PTIMERAPCROUTINE callback, LPVOID arg, BOOL resume)
{
    assert(h == timer && when->QuadPart == -10000 && !period);
    if (fail_arm) return FALSE;
    ++armed;
    due = now + 1000;
    return TRUE;
}

static DWORD WINAPI wait_many(DWORD count, const HANDLE *objects, BOOL all, DWORD ms)
{
    assert((count == 1 || count == 2) && objects[0] == timer);
    assert(!all && ms == INFINITE && due);
    waits++;
    if (fail_wait) return WAIT_FAILED;
    if (count == 2) {
        assert(objects[1] == changed);
        if (storm || (hint && hint < due)) {
            if (hint > now) now = hint;
            hint = 0;
            return WAIT_OBJECT_0 + 1;
        }
    }
    if (now < due) now = due;
    due = 0;
    return WAIT_OBJECT_0;
}

static DWORD WINAPI wait_one(HANDLE h, DWORD ms)
{
    if (h == timer) {
        assert(ms == INFINITE);
        return wait_many(1, &h, FALSE, ms);
    }
    assert(h == changed && ms <= 1);
    if (hint && hint <= now + 1000 * ms) {
        if (now < hint) now = hint;
        hint = 0;
        return WAIT_OBJECT_0;
    }
    now += 1000 * ms;
    return WAIT_TIMEOUT;
}

static void WINAPI nap(DWORD ms)
{
    assert(ms == 1);
    now += 1000;
    ++sleeps;
}

#undef log_info
#define log_info(...) printf(__VA_ARGS__)
#define SetWaitableTimer arm_timer
#define WaitForMultipleObjects wait_many
#define WaitForSingleObject wait_one
#define QueryPerformanceCounter counter
#define Sleep nap
#include "gfdmhook1/timing.c"
#undef Sleep
#undef QueryPerformanceCounter
#undef WaitForSingleObject
#undef WaitForMultipleObjects
#undef SetWaitableTimer

static uint32_t sample(bool consume)
{
    assert(!consume && input_busy == (LONG)contended); /* no wait ownership during mapper calls */
    ++reads;
    uint32_t observed = gfdm_drum_sample(&pads, level, false, now, 50000);
    if (press_during_merge) {
        press_during_merge = false;
        hint = now + 17;
        level = 1u << 10;
    }
    return observed;
}

static void check_idle(void)
{
    uint32_t key = 1u << 10;
    uint64_t start = now;
    assert(!gfdm_timing_read_jamma(sample));
    assert(reads == 1 && now == start + 1000);
    assert(!gfdm_timing_read_jamma(sample));
    assert(reads == 3 && now == start + 3000 && idle_merges == 1);
    press_during_merge = true;
    assert(gfdm_timing_read_jamma(sample) == key);
    assert(reads == 5 && now == start + 4017 && early_reads == 1);
    assert(pads.pressed_at[0] == now && input_armed);
    /* A second edge in the protected window is sampled at the original
       deadline, never a new full millisecond after the first edge. */
    level = 0;
    hint = now + 13;
    assert(!gfdm_timing_read_jamma(sample));
    assert(reads == 6 && now == start + 5000 && !input_armed && !hint);
    assert(gfdm_drum_sample(&pads, 0, true, now, 50000) == key);
    assert(!gfdm_drum_sample(&pads, 0, true, now, 50000));

    /* Silent level change (e.g. GetAsyncKeyState without a Raw message).
       All nonzero samples, holds and releases are published individually. */
    level = UINT32_C(0x40000407);
    for (int i = 0; i < 64; ++i) {
        assert(gfdm_timing_read_jamma(sample) == level);
        assert(reads == (unsigned int)i + 7);
    }
    level = 0;
    assert(!gfdm_timing_read_jamma(sample));
    assert(reads == 71);
    now += 80000;
    assert(!gfdm_timing_read_jamma(sample));
    assert(reads == 72); /* do not extend a stall */
}

static void check_storm(void)
{
    uint64_t start = now;
    unsigned int arms = armed, first = reads;
    storm = true;
    while (now < start + 100000) {
        assert(!gfdm_timing_read_jamma(sample));
        assert(reads - first < 180);
    }
    storm = false;
    assert(now <= start + 101000);
    assert(armed - arms >= 100 && armed - arms <= 101);
    assert(reads - first >= 100);
}

static void check_fallback(void)
{
    unsigned int first = reads;
    next_hint = 0;
    fail_arm = true;
    assert(!gfdm_timing_read_jamma(sample));
    fail_arm = false;
    fail_wait = true;
    assert(!gfdm_timing_read_jamma(sample));
    fail_wait = false;
    contended = true;
    input_busy = 1;
    assert(!gfdm_timing_read_jamma(sample));
    assert(sleeps == 1);
    input_busy = 0;
    contended = false;
    input_timer = NULL;
    hint = now + 42;
    uint64_t before = now;
    assert(!gfdm_timing_read_jamma(sample));
    assert(now == before + 42);
    assert(!gfdm_timing_read_jamma(sample));
    assert(sleeps == 2 && reads == first + 5);
    input_timer = timer;
    input_event = NULL;
    for (int i = 0; i < 8; ++i)
        assert(!gfdm_timing_read_jamma(sample));
    assert(reads == first + 13); /* old geninput, no change to IOCTL cadence */
}

int main(void)
{
    frequency = 1000000;
    report_stats = true;
    timer = input_timer = CreateEvent(NULL, FALSE, FALSE, NULL);
    changed = CreateEvent(NULL, FALSE, FALSE, NULL);
    assert(timer && changed);
    gfdm_timing_set_input_event(changed);
    check_idle();
    check_storm();
    check_fallback();
    input_event = changed;
    gfdm_timing_fini();
    assert(!input_event && !input_timer && !input_armed);
    printf("PASS: JAMMA idle, edges, coalescing, noise and fallback (%u waits)\n", waits);
    return 0;
}

#include <windows.h>

#include "gfdmhook1/timing.h"
#include "util/log.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

struct frame_clock {
    uint64_t next;
    uint64_t period;
    uint64_t tolerance;
    double fraction;
    double carry;
};

static struct frame_clock frame;
static uint64_t frequency;
static HANDLE frame_timer, input_timer;
static volatile LONG input_busy;
static bool report_stats;
static volatile LONG input_reads, input_max_us;
static uint64_t last_input;

static void frame_init(struct frame_clock *clock, uint64_t freq, float fps)
{
    *clock = (struct frame_clock) {0};
    if (fps > 0 && fps <= freq) {
        double interval = freq / (double) fps;
        if (interval >= (double) UINT64_MAX)
            return;
        clock->period = (uint64_t) interval;
        clock->fraction = interval - clock->period;
        /* Recover small wake-up errors without issuing a burst of short
           frames after a stall, window switch or blocking presentation. */
        clock->tolerance = min(clock->period / 8, freq / 500);
    }
}

static void frame_advance(struct frame_clock *clock, uint64_t now)
{
    if (!clock->next || now - clock->next > clock->tolerance) {
        clock->next = now;
        clock->carry = 0;
    }
    clock->next += clock->period;
    clock->carry += clock->fraction;
    if (clock->carry >= 1.0) {
        clock->next++;
        clock->carry -= 1.0;
    }
}

uint64_t gfdm_timing_frequency(void)
{
    return frequency;
}

uint64_t gfdm_timing_now(void)
{
    LARGE_INTEGER time;
    QueryPerformanceCounter(&time);
    return (uint64_t) time.QuadPart;
}

uint64_t gfdm_timing_pad_lifetime(void)
{
    /* Discard stale, released hits after 50 ms (three nominal frames). */
    return frequency / 20;
}

static HANDLE precise_timer(void)
{
    return CreateWaitableTimerExW(NULL, NULL,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_MODIFY_STATE | SYNCHRONIZE);
}

void gfdm_timing_init(float fps, bool stats)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    frequency = (uint64_t) freq.QuadPart;
    report_stats = stats;
    frame_init(&frame, frequency, fps);
    if (frame.period)
        frame_timer = precise_timer();
    input_timer = precise_timer();
    log_info("GFDM timing: %.3f Hz, frame=%s input=%s stats=%s", fps,
        !frame.period ? "off" : frame_timer ? "high-res" : "sleep",
        input_timer ? "high-res" : "sleep", stats ? "on" : "off");
}

void gfdm_timing_fini(void)
{
    /* DLL detach: only release owned kernel handles here. */
    if (frame_timer)
        CloseHandle(frame_timer);
    if (input_timer)
        CloseHandle(input_timer);
    frame_timer = input_timer = NULL;
}

static bool wait_relative(HANDLE timer, uint64_t units)
{
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG) units;
    return SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE) &&
        WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0;
}

void gfdm_timing_wait_frame(void)
{
    uint64_t now, guard;

    if (!frame.period)
        return;

    now = gfdm_timing_now();
    guard = frame_timer ? frequency * 3 / 4000 : frequency / 500;
    while (now < frame.next) {
        uint64_t left = frame.next - now;
        if (left > guard) {
            /* Cap individual sleeps to keep conversion in range even for
               very low limits. Always recheck the absolute QPC deadline. */
            if (!frame_timer || !wait_relative(frame_timer,
                    min(left - guard, frequency) * 10000000 / frequency))
                Sleep(1);
        } else {
            YieldProcessor();
        }
        now = gfdm_timing_now();
    }
    frame_advance(&frame, now);
}

void gfdm_timing_wait_input(void)
{
    /* Preserve the native interrupt wait outside the input lock. Never let
       a second reader rearm the timer while the first one is waiting. */
    if (InterlockedCompareExchange(&input_busy, 1, 0)) {
        Sleep(1);
        return;
    }
    if (!input_timer || !wait_relative(input_timer, 10000))
        Sleep(1);

    if (report_stats) {
        uint64_t now = gfdm_timing_now();
        if (last_input) {
            LONG us = (LONG) ((now - last_input) * 1000000 / frequency);
            if (us > input_max_us)
                InterlockedExchange(&input_max_us, us);
        }
        last_input = now;
        InterlockedIncrement(&input_reads);
    }
    InterlockedExchange(&input_busy, 0);
}

void gfdm_timing_presented(void)
{
    static uint64_t last, total, longest;
    static unsigned int count, over25;
    uint64_t now, delta;

    if (!report_stats)
        return;
    now = gfdm_timing_now();
    if (!last) {
        InterlockedExchange(&input_reads, 0);
        InterlockedExchange(&input_max_us, 0);
        last = now;
        return;
    }
    delta = now - last;
    last = now;
    total += delta;
    longest = max(longest, delta);
    if (delta > frequency / 40)
        over25++;
    if (++count == 300) {
        log_info("GFDM timing: 300 presents avg=%.3f ms max=%.3f ms "
                 "over25=%u JAMMA wakes=%ld max gap=%.3f ms",
            total * 1000.0 / frequency / count, longest * 1000.0 / frequency,
            over25, InterlockedExchange(&input_reads, 0),
            InterlockedExchange(&input_max_us, 0) / 1000.0);
        total = longest = 0;
        count = over25 = 0;
    }
}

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
static HANDLE frame_timer, input_timer, input_event;
static bool input_armed;
static uint64_t next_hint;
static volatile LONG early_reads, idle_merges;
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

void gfdm_timing_set_input_event(HANDLE event)
{
    input_event = event;
}

void gfdm_timing_fini(void)
{
    /* DLL detach: only release owned kernel handles here. */
    if (frame_timer)
        CloseHandle(frame_timer);
    if (input_timer)
        CloseHandle(input_timer);
    if (input_event)
        CloseHandle(input_event);
    frame_timer = input_timer = input_event = NULL;
    input_armed = false;
    next_hint = last_input = 0;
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

enum input_wake { INPUT_FALLBACK, INPUT_TIMER, INPUT_HINT };

static enum input_wake input_wait(void)
{
    LARGE_INTEGER due;
    due.QuadPart = -10000; /* one millisecond */
    if (!input_event) {
        if (!input_timer || !wait_relative(input_timer, 10000))
            Sleep(1);
        return INPUT_FALLBACK;
    }

    /* The timer stays armed when a report wins. A flood of reports cannot
       restart it or replace the periodic polls needed by GetAsyncKeyState
       and MIDI releases. One extra sample per timer, at most one per 1.5 ms. */
    bool accept = !input_armed && gfdm_timing_now() >= next_hint;
    if (input_timer && (input_armed ||
        SetWaitableTimer(input_timer, &due, 0, NULL, NULL, FALSE))) {
        HANDLE handles[] = {input_timer, input_event};
        DWORD result = WaitForMultipleObjects(accept ? 2 : 1, handles, FALSE, INFINITE);
        input_armed = result == WAIT_OBJECT_0 + 1;
        if (input_armed) {
            next_hint = gfdm_timing_now() + frequency * 3 / 2000;
            return INPUT_HINT;
        }
        if (result == WAIT_OBJECT_0) {
            /* Coalesce any burst queued during the protected wait. Do this
               before sampling, never after reading the device state. */
            if (!accept) WaitForSingleObject(input_event, 0);
            return INPUT_TIMER;
        }
    }

    /* Older Windows builds may lack high-resolution timers. Keep a finite
       timeout here, and never merge polls on the coarse fallback. */
    if (accept) {
        DWORD result = WaitForSingleObject(input_event, 1);
        if (result == WAIT_OBJECT_0) {
            next_hint = gfdm_timing_now() + frequency * 3 / 2000;
            return INPUT_HINT;
        }
        if (result == WAIT_TIMEOUT) return INPUT_FALLBACK;
    }
    Sleep(1);
    return INPUT_FALLBACK;
}

static enum input_wake gfdm_timing_wait_input(void)
{
    /* The asynchronous native reader normally owns this timer alone. */
    if (InterlockedCompareExchange(&input_busy, 1, 0)) {
        Sleep(1);
        return INPUT_FALLBACK;
    }
    enum input_wake wake = input_wait();

    if (report_stats) {
        uint64_t now = gfdm_timing_now();
        if (last_input) {
            LONG us = (LONG) ((now - last_input) * 1000000 / frequency);
            if (us > input_max_us)
                InterlockedExchange(&input_max_us, us);
        }
        last_input = now;
        InterlockedIncrement(&input_reads);
        if (wake == INPUT_HINT) InterlockedIncrement(&early_reads);
    }
    InterlockedExchange(&input_busy, 0);
    return wake;
}

struct jamma_reader {
    uint64_t last_report;
    uint64_t last_active;
};

static bool merge_idle(const struct jamma_reader *reader, enum input_wake wake,
                       uint32_t state, uint64_t now, uint64_t freq)
{
    return wake == INPUT_TIMER && !state && reader->last_report &&
        now - reader->last_report < freq / 500 &&
        now - reader->last_active >= freq / 20;
}

uint32_t gfdm_timing_read_jamma(uint32_t (*sample)(bool))
{
    static __thread struct jamma_reader reader;
    enum input_wake wake = gfdm_timing_wait_input();
    uint32_t state = sample(false);
    uint64_t now = gfdm_timing_now();

    /* Merge at most ONE redundant idle completion. Still run the complete
       mapper and latch at every wake, including the first one. Never delay
       a press, a release, or the first sample after a scheduling stall. */
    if (merge_idle(&reader, wake, state, now, frequency)) {
        if (report_stats) InterlockedIncrement(&idle_merges);
        gfdm_timing_wait_input();
        state = sample(false);
        now = gfdm_timing_now();
    }
    if (state) reader.last_active = now;
    reader.last_report = now;
    return state;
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
        InterlockedExchange(&early_reads, 0);
        InterlockedExchange(&idle_merges, 0);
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
                 "over25=%u JAMMA wakes=%ld max gap=%.3f ms early=%ld idle merges=%ld",
            total * 1000.0 / frequency / count, longest * 1000.0 / frequency,
            over25, InterlockedExchange(&input_reads, 0),
            InterlockedExchange(&input_max_us, 0) / 1000.0,
            InterlockedExchange(&early_reads, 0), InterlockedExchange(&idle_merges, 0));
        total = longest = 0;
        count = over25 = 0;
    }
}

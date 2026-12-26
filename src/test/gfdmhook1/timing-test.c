#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <windows.h>

#include "gfdmhook1/drum.h"
#include "util/log.h"

#undef log_info
#define log_info(...) printf(__VA_ARGS__)
#include "gfdmhook1/timing.c"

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

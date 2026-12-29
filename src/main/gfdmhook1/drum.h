#ifndef GFDMHOOK1_DRUM_H
#define GFDMHOOK1_DRUM_H

#include <stdbool.h>
#include <stdint.h>

/* Only the six pad actions participate, never START, navigation or system
   switches. The async reader and game queries share the input lock. */
static const uint32_t gfdm_drum_bits[] = {
    1u << 10, 1u << 12, 1u << 14, 1u << 16, 1u << 18, 1u << 22};

struct gfdm_drum_latch {
    uint32_t sampled;
    uint32_t reported;
    uint32_t pending;
    uint64_t pressed_at[6];
};

static inline uint32_t gfdm_drum_sample(
    struct gfdm_drum_latch *latch, uint32_t state, bool consume,
    uint64_t now, uint64_t lifetime)
{
    const uint32_t *pads = gfdm_drum_bits;
    const uint32_t mask = pads[0] | pads[1] | pads[2] | pads[3] |
        pads[4] | pads[5];
    uint32_t current = state & mask;
    uint32_t rising = current & ~latch->sampled;

    latch->sampled = current;
    if (rising || (consume && latch->pending)) {
        for (unsigned int i = 0; i < 6; i++) {
            if (rising & pads[i]) {
                /* Keep at most one undelivered strike per pad. */
                latch->pressed_at[i] = now;
                latch->pending |= pads[i];
            } else if (consume && now - latch->pressed_at[i] > lifetime) {
                latch->pending &= ~pads[i];
            }
        }
    }
    if (!consume)
        return state;

    /* sys_input_update derives rising = current & ~previous. If an entire
       release and retrigger fit between game reads, expose the low sample
       first and keep that pad pending for the next bank-0 read. */
    latch->reported = (current | latch->pending) &
        ~(latch->reported & latch->pending);
    latch->pending &= ~latch->reported;
    return (state & ~mask) | latch->reported;
}

/* DM uses bank 0 for pads/START and bank 1 for menu navigation. */
static inline uint32_t gfdm_drum_input(uint32_t state, int bank)
{
    uint32_t result = 0;
    if (bank == 0) {
        if (state & (1u << 8)) result |= 0x0004;
        if (state & (1u << 10)) result |= 0x0020;
        if (state & (1u << 12)) result |= 0x0040;
        if (state & (1u << 14)) result |= 0x0080;
        if (state & (1u << 16)) result |= 0x0100;
        if (state & (1u << 18)) result |= 0x0200;
        if (state & (1u << 22)) result |= 0x0800;
    } else if (bank == 1) {
        if (state & (1u << 15)) result |= 0x0080;
        if (state & (1u << 17)) result |= 0x0100;
    }
    return result;
}

#endif

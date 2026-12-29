#ifndef GFDMHOOK1_DRUM_PHASE_H
#define GFDMHOOK1_DRUM_PHASE_H

#include <stdbool.h>
#include <stdint.h>

struct gfdm_drum_latch;

void gfdm_drum_phase_apply(unsigned int version);
void gfdm_drum_phase_capture(const struct gfdm_drum_latch *pads,
                             uint32_t previous, uint64_t now);
void gfdm_drum_phase_end(bool stats);

#endif

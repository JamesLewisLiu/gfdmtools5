#ifndef GFDMHOOK1_TIMING_H
#define GFDMHOOK1_TIMING_H

#include <stdbool.h>
#include <stdint.h>

void gfdm_timing_init(float fps, bool stats);
void gfdm_timing_fini(void);
void gfdm_timing_wait_frame(void);
void gfdm_timing_wait_input(void);
void gfdm_timing_presented(void);
uint64_t gfdm_timing_now(void);
uint64_t gfdm_timing_frequency(void);
uint64_t gfdm_timing_pad_lifetime(void);

#endif

#ifndef GFDMHOOK1_TIMING_H
#define GFDMHOOK1_TIMING_H

#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

void gfdm_timing_init(float fps, bool stats);
void gfdm_timing_fini(void);
void gfdm_timing_wait_frame(void);
/* Takes ownership of the optional synchronization handle before P3IO starts. */
void gfdm_timing_set_input_event(HANDLE event);
uint32_t gfdm_timing_read_jamma(uint32_t (*sample)(bool));
void gfdm_timing_presented(void);
uint64_t gfdm_timing_now(void);
uint64_t gfdm_timing_frequency(void);
uint64_t gfdm_timing_pad_lifetime(void);

#endif

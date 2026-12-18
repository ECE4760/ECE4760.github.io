#ifndef AEC_H
#define AEC_H

#include <stdint.h>

void aec_init(void);
void aec_reset_history(void);
void aec_process(const int16_t *far_end, const int16_t *near_end, int16_t *out, int n);
void aec_get_counts(uint32_t *fallback, uint32_t *resets, uint32_t *promoted);

#endif
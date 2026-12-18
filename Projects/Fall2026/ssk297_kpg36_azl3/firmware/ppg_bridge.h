#ifndef PPG_BRIDGE_H
#define PPG_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Red + IR sample rate configured by ppg_init() (no on-chip averaging).
#define PPG_SAMPLE_RATE_HZ 100

// One raw MAX30102 FIFO sample. red and ir are 18-bit ADC counts.
typedef struct {
    uint64_t t_us;   // estimated capture time, same clock as time_us_64()
    uint32_t red;
    uint32_t ir;
} ppg_sample_t;

// Initialize the PPG sensor on i2c0 using the specified GPIO pins.
bool ppg_init(unsigned int sda_pin, unsigned int scl_pin);

// Call about every 20 ms from foreground code. Drains the sensor FIFO over
// I2C and copies up to max_out raw samples into out, oldest first.
// Returns the number of samples written, or -1 if samples were lost because
// the driver's buffer overflowed since the last call.
int ppg_poll(ppg_sample_t *out, int max_out);

#ifdef __cplusplus
}
#endif

#endif

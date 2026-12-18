#ifndef CORE1_H
#define CORE1_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Duration of the palm-up rest at the start of calibration, in microseconds.
#define CORE1_CALIBRATION_REST_US 4800000u

// Call all functions below from the Core 0 foreground, outside the sampling IRQ.

// Initialize the event queue and launch Core 1 on the first successful call.
// Returns false if queue initialization fails.
bool core1_start(void);

// Send each Core 0 state transition (0 through 5) before submitting samples
// for the new state. Use the same microsecond clock for transitions and frames.
// State 2 starts with CORE1_CALIBRATION_REST_US of palm-up rest, then begins
// the calibration hold. The transition to state 3 ends the hold and triggers
// fitting. State 4 scores exercise holds, state 0 clears calibration validity,
// and states 1, 3, and 5 pause prediction.
// Returns false if Core 1 has yet to start or the state is out of range.
// A transition waits for queue space. Repeating the current state is a no-op.
bool core1_set_state(unsigned int state, uint64_t time_us);

// Submit a logger payload before COBS encoding during calibration or exercise.
// E carries EMG, I carries IMU, and P carries red and infrared PPG samples when
// FATIGUE_ENABLE_PPG is enabled. D and S frames go to the logger only.
// A true return means the sample was copied into the queue. A full queue,
// inactive prediction, or an invalid frame returns false immediately.
bool core1_submit_frame(uint8_t type, uint64_t time_us, const void *payload, size_t payload_size);

// Returns whether a successful fit is available. Core 1 fits asynchronously,
// and a previous fit remains usable if a recalibration is rejected.
bool core1_is_calibrated(void);

// Returns true and writes a fresh score from 0 to 100 to *score during state 4.
// Otherwise, returns false and leaves the output untouched.
bool core1_read_fatigue(uint8_t *score);

#endif

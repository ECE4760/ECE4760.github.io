#ifndef PREDICTIVE_H
#define PREDICTIVE_H

#include <stdbool.h>
#include <stdint.h>

// Include an optional model that uses red and infrared optical samples.
#ifndef FATIGUE_ENABLE_PPG
#define FATIGUE_ENABLE_PPG 1
#endif

// Include features that track how EMG and IMU measurements change within a hold.
#ifndef FATIGUE_ENABLE_TRENDS
#define FATIGUE_ENABLE_TRENDS 1
#endif

// Nominal sensor sampling periods in microseconds.
#define FATIGUE_EMG_PERIOD_US 750u
#define FATIGUE_IMU_PERIOD_US 10000u
#define FATIGUE_PPG_PERIOD_US 10000u

// Full window lengths in samples. Keep these powers of two for the rings and FFT.
#define FATIGUE_EMG_SAMPLES 2048u
#define FATIGUE_IMU_SAMPLES 128u

// Update cadence and minimum time after the start of a hold, in microseconds.
#define FATIGUE_UPDATE_US 960000u
#define FATIGUE_SETTLE_US (3u * FATIGUE_UPDATE_US)

enum { FATIGUE_UNAVAILABLE = -1 };

// Use this single predictor instance from one core. Feed samples in acquisition
// order and use the same 32-bit microsecond clock for samples and updates.

// Clear samples and fitted models, and prepare the FFT tables.
void fatigue_init(void);

// Start collecting the resting pose from IMU windows during calibration.
void fatigue_begin_rest(void);

// Pass true after the calibration rest phase to collect training windows.
// Pass false to start an exercise hold using a saved fit.
void fatigue_begin_hold(bool calibrating);

// Add one raw 12-bit EMG ADC reading, timestamped at acquisition.
void fatigue_add_emg(uint32_t sample_us, uint16_t raw);

// Add one IMU sample with X, Y, and Z acceleration in g and angular velocity
// in degrees per second.
void fatigue_add_imu(uint32_t sample_us, const float accel[3], const float gyro[3]);

// Call every FATIGUE_UPDATE_US after feeding the latest IMU sample. Pass the
// time since the current rest or hold began as elapsed_us. Rest and calibration
// updates collect data. Exercise updates return the EMG/IMU score from 0 to 100
// when the fit and sensor windows are valid. All other updates return
// FATIGUE_UNAVAILABLE.
int fatigue_update(uint32_t update_us, uint32_t elapsed_us);

// Finish calibration using the time from the start of the hold to the stop
// press. Returns true if the fit succeeds. A failed retry keeps any previous fit.
bool fatigue_finish_calibration(uint32_t hold_us);

#if FATIGUE_ENABLE_PPG
// Add one timestamped pair of raw red and infrared sensor readings.
void fatigue_add_ppg(uint32_t sample_us, uint32_t red, uint32_t ir);

// Read after fatigue_update(). Returns the optical model's score when usable
// or the same result as fatigue_update() otherwise.
int fatigue_ppg_score(void);

// Returns whether the latest update used the model with optical features.
bool fatigue_ppg_used(void);

// Returns the number of usable optical windows in the last successful calibration.
unsigned int fatigue_ppg_training_windows(void);
#endif

#endif

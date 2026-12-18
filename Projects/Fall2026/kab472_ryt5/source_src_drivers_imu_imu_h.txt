//sensor readings include acceleration, angular velocity, and saturation information for capture validation.
#ifndef SPORTS_IMU_H
#define SPORTS_IMU_H
#include <stdbool.h>
#include <stdint.h>
#define IMU_HZ 100u
#define GRAVITY 9.80665f
//maximum per-axis stationary offset from [0, 0, gravity], in m/s^2.
#define IMU_CAL_ACCEL_OFFSET_MAX 2.0f
typedef struct { float a[3], g[3]; uint8_t near_rail; } ImuReading;
typedef struct { float a[3], g[3]; } ImuBias;
//initialize the i2c sensor and check configuration writes so failures can be reported at startup.
bool imu_init(void);
const char *imu_init_report(void);
//read one sensor sample and convert raw axes to acceleration and angular-rate units.
bool imu_read(ImuReading *reading);
//keep level, stationary, +Z up. Single-pose offset estimate, not scale calibration.
//measure stationary samples and reject unsuitable captures before publishing new bias offsets.
bool imu_calibrate(ImuBias *bias);
const char *imu_calibration_report(void);
#endif

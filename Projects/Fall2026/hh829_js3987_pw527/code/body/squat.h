#ifndef SNOWRUN_SQUAT_H
#define SNOWRUN_SQUAT_H
#include <stdbool.h>
#include "mpu6050.h"
typedef struct {
    float gravity[3], velocity, height, peak, low;
    float gyro_bias[3], accel_bias, still_seconds;
    float down_seconds;             // time since the "down" half was detected
    bool still;
    bool have_gravity, down, active;
} squat_t;
void squat_init(squat_t *s);
void squat_start(squat_t *s);
// True exactly once per task. dt is in seconds.
bool squat_update(squat_t *s, const mpu6050_raw_t *raw, float dt);
#endif

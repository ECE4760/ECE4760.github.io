//map the rotated controller mounting into the coordinate system used by the training recordings.
#ifndef SPORTS_CONTROLLER_ORIENTATION_H
#define SPORTS_CONTROLLER_ORIENTATION_H
#include "drivers/imu/imu.h"
//current mount: +X left, +Y toward player, +Z up.
//training mount confirmed by user: +X right, +Y away, +Z up.
//apply after subtracting bias measured in the sensor's native frame.
static inline void controller_to_training_frame(ImuReading *r){
    for(int axis=0;axis<2;axis++){r->a[axis]=-r->a[axis];r->g[axis]=-r->g[axis];}
}
#endif

//shared capture states and operation codes keep the controller and ground station in agreement.
#ifndef SPORTS_CONTROL_H
#define SPORTS_CONTROL_H
/* Values are part of the controller/ground wire protocol. */
enum { NEED_CAL, READY, CALIBRATING, COUNTDOWN, RECORDING, PLAYING, BAD_CAPTURE, SENSOR_ERROR };
enum { OP_STOP, OP_CAL, OP_THROW };
#endif

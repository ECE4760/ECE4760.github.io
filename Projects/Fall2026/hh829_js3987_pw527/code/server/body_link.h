#ifndef SNOWRUN_BODY_LINK_H
#define SNOWRUN_BODY_LINK_H
#include <stdbool.h>
#include <stdint.h>
bool body_link_init(void);
// Starts a new task only when the previous task has finished.
bool body_link_start(void);
void body_link_poll(void);
bool body_link_take_completed(uint32_t *task_id);

// Latest squat estimate from the body unit, for the screen.
typedef struct {
    bool  live;          // a status arrived in the last 500 ms
    bool  for_task;      // it belongs to the task the server is waiting for
    bool  active, down, imu_ok;
    float height_m, peak_m, low_m;
} body_status_view_t;
void body_link_status(body_status_view_t *out);
// Print a log line when status packets from the body stopped for over 300 ms.
void body_link_report_gaps(void);
#endif

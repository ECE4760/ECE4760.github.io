// UDP messages for one body exercise. Values are little-endian.
#ifndef SNOWRUN_BODY_PROTOCOL_H
#define SNOWRUN_BODY_PROTOCOL_H
#include <stdint.h>
#include "protocol.h"
#define BODY_MAGIC 0x59424b53u
#define BODY_VERSION 1
#define BODY_PORT 4212
// One recovery squat: more than this far down, then this far back up
// (metres, as estimated by the waist IMU). Used by the body unit to decide
// and by the server to draw the squat meter. The IMU estimate tends to read
// low and drifts, so this is kept well under a real squat (30-40 cm).
#define BODY_SQUAT_M 0.10f
// External hotspots need a third free static address in wifi_local.h.
#ifndef SKI_BODY_IP
#if SKI_WIFI_EXTERNAL_AP
#error "Define SKI_BODY_IP in wifi_local.h for the body unit"
#else
#define SKI_BODY_IP "192.168.4.3"
#endif
#endif
#define BODY_IP SKI_BODY_IP
enum { BODY_START = 1, BODY_COMPLETE = 2, BODY_ACK = 3, BODY_STATUS = 4 };
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint8_t version;
    uint8_t type;
    uint16_t reserved;
    uint32_t task_id;
} body_message_t;
_Static_assert(sizeof(body_message_t) == 12, "body message size");

// Body -> server, about 20 times a second: the squat estimate, so the server
// can show the player how far they have gone down and back up. Heights are
// relative to where the current task started (millimetres, up = positive).
#define BODY_STATUS_EVERY_MS 50
#define BODY_FLAG_ACTIVE 0x01      // a task is running
#define BODY_FLAG_DOWN   0x02      // the "down" half is done; now waiting for "up"
#define BODY_FLAG_IMU_OK 0x04
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint8_t version;
    uint8_t type;                  // BODY_STATUS
    uint8_t flags;                 // BODY_FLAG_*
    uint8_t reserved;
    uint32_t task_id;              // task the estimate belongs to (0 = none yet)
    int16_t height_mm;             // now
    int16_t peak_mm;               // highest point before going down
    int16_t low_mm;                // lowest point after going down
    int16_t reserved2;
} body_status_t;
_Static_assert(sizeof(body_status_t) == 20, "body status size");
#endif

//shared packet layout carries commands, acknowledgments, controller status, and raw sample chunks.
#ifndef SPORTS_WIRE_H
#define SPORTS_WIRE_H
#include <stdint.h>
#include <stdbool.h>
#include "games/bowling/bowling.h"
#define WIRE_MAGIC 0x50535031u
#define WIRE_VERSION 3u
enum { WIRE_COMMAND=1, WIRE_STATUS=2 };
#include "common/control.h"
//native IEEE754 little-endian RP2040 peers; state values are in common/control.h.
enum { WIRE_RAW_MAX=300, WIRE_RAW_CHUNK=8 };
typedef struct { uint32_t elapsed_us; float a[3],g[3]; } WireSample;
typedef struct {
    uint32_t magic,version,kind,session,sequence,target,request,operation;
    uint32_t state,phase,countdown,healthy,calibrated,joy_x,joy_y,select_count,menu_count;
    uint32_t samples,errors,missed,rail;
    BowlThrow shot;
    char calibration_error[128];
    uint32_t raw_total,raw_start,raw_count;
    WireSample raw[WIRE_RAW_CHUNK];
} WirePacket;
_Static_assert(sizeof(float)==4 && sizeof(BowlThrow)==72 && sizeof(WirePacket)==520,"Wire ABI changed: bump version");
bool wire_valid(const WirePacket *p, unsigned length, unsigned kind);
bool wire_newer(uint32_t sequence,uint32_t previous);
#endif

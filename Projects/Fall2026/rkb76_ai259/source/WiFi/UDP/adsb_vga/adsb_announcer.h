#ifndef ADSB_ANNOUNCER_H
#define ADSB_ANNOUNCER_H
#include "adsb_decoder.h"

#define ADSB_ANNOUNCE_GRACE_MS 6000u

typedef struct {
    uint32_t icao;
    char callsign[9];
    uint8_t category_type, category;
    int altitude_ft;
    bool altitude_valid;
} adsb_announcement_t;

typedef struct {
    uint32_t icao;
    uint64_t discovered_ms, track_first_seen_ms;
    bool pending, announced;
} adsb_announcement_state_t;

typedef struct {
    adsb_announcement_state_t states[ADSB_MAX_AIRCRAFT];
    uint32_t generation;
} adsb_announcer_t;

typedef bool (*adsb_announcement_submit_t)(void *context, const adsb_announcement_t *message);

void adsb_announcer_init(adsb_announcer_t *announcer);
void adsb_announcer_poll(adsb_announcer_t *announcer, const adsb_tracker_t *tracker,
                         double receiver_lat, double receiver_lon, double range_mi,
                         uint64_t now_ms, adsb_announcement_submit_t submit, void *context);
#endif

#ifndef ADSB_DECODER_H
#define ADSB_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADSB_MAX_AIRCRAFT 64
#define ADSB_POSITION_TTL_MS 30000u
#define ADSB_TRACK_TTL_MS 120000u
#define ADSB_HISTORY_CAPACITY 32u
#define ADSB_HISTORY_INTERVAL_MS 2000u
#define ADSB_HISTORY_TTL_MS 60000u

typedef struct {
    float latitude, longitude;
    uint64_t source_ms, arrival_ms;
} adsb_track_point_t;

typedef struct {
    bool valid;
    double lat, lon; /* CPR fractions, not degrees. */
    uint64_t source_ms, arrival_ms;
    int altitude_ft;
    bool altitude_valid;
} adsb_cpr_t;

typedef struct {
    uint32_t icao; /* Zero marks an unused slot. */
    char callsign[9];
    uint8_t category_type, category;
    uint64_t first_seen_ms, last_seen_ms, identification_ms;
    adsb_cpr_t cpr[2];
    bool position_valid, altitude_valid;
    double latitude, longitude;
    int altitude_ft;
    uint64_t position_ms, position_source_ms;
    adsb_track_point_t history[ADSB_HISTORY_CAPACITY];
    unsigned history_start, history_count;
} adsb_aircraft_t;

typedef struct {
    adsb_aircraft_t aircraft[ADSB_MAX_AIRCRAFT];
    uint32_t valid_frames, bad_packets, bad_crc, unsupported, positions, evictions;
    uint32_t generation; /* Changes when aircraft/source state is explicitly cleared. */
    uint64_t latest_source_ms, latest_sequence, source_id;
    bool source_valid;
} adsb_tracker_t;

typedef struct {
    unsigned char bytes[14];
    uint64_t source_ms, sequence;
    bool has_sequence;
} adsb_packet_t;

typedef struct {
    double distance_mi, bearing_deg;
    double east_mi, north_mi;
} adsb_relative_t;

void adsb_tracker_init(adsb_tracker_t *tracker);
/* Clear aircraft/clock on a sender change, retaining diagnostic counters. */
void adsb_tracker_clear_aircraft(adsb_tracker_t *tracker);
bool adsb_parse_packet(const char *json, size_t size, adsb_packet_t *out);
/* False for malformed, CRC-invalid, or unsupported packets. */
bool adsb_tracker_receive(adsb_tracker_t *tracker, const char *json,
                          size_t size, uint64_t arrival_ms);
bool adsb_tracker_receive_from(adsb_tracker_t *tracker, const char *json,
                               size_t size, uint64_t arrival_ms, uint64_t source_id);
void adsb_tracker_prune(adsb_tracker_t *tracker, uint64_t now_ms);
bool adsb_aircraft_visible(const adsb_aircraft_t *aircraft, uint64_t now_ms);
adsb_relative_t adsb_relative(double receiver_lat, double receiver_lon,
                             double aircraft_lat, double aircraft_lon);
/* Chronological sampled history; NULL for an invalid index or expired point. */
const adsb_track_point_t *adsb_history_point(const adsb_aircraft_t *aircraft,
                                          unsigned index, uint64_t now_ms);

#endif

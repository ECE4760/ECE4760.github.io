#ifndef ADSB_MAP_H
#define ADSB_MAP_H
#include "adsb_decoder.h"
#include "adsb_controls.h"

typedef struct adsb_map_config {
    double latitude, longitude, range_mi;
    uint32_t received, dropped;
    uint64_t last_packet_ms;
    bool network_ready;
    const char *error;
    
    // select and highlight vars
    uint32_t selected_icao; 
    unsigned selected_index; //fallback when plane disappear
    unsigned list_top; //for sidebar top of list
    bool details;
    adsb_controls_t controls;
} adsb_map_config_t;

/* Draws a complete 640x480 frame into the VGA library's back buffer. */
void adsb_map_draw(const adsb_tracker_t *tracker, const adsb_map_config_t *config,
                   uint64_t now_ms);

/* Highlighting for rows and press/aircraft specfics. */
void adsb_map_select(const adsb_tracker_t *tracker, adsb_map_config_t *config, uint64_t now_ms, int steps);

#endif

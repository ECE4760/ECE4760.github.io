/*
Aircraft announcement scheduling

Decides which aircraft to announce and hands a copy of the flight data to the audio player
*/

#include "adsb_announcer.h"
#include <string.h>

// Clear the discovery state before tracking any aircraft
void adsb_announcer_init(adsb_announcer_t *a) { memset(a, 0, sizeof(*a)); }

// Submit one announcement per visible aircraft track after its fields are ready or the grace period ends
void adsb_announcer_poll(adsb_announcer_t *announcer, const adsb_tracker_t *tracker,
                         double receiver_lat, double receiver_lon, double range_mi,
                         uint64_t now_ms, adsb_announcement_submit_t submit, void *context) {
    // A tracker reset starts a new set of discoveries
    if (announcer->generation != tracker->generation) {
        adsb_announcer_init(announcer);
        announcer->generation = tracker->generation;
    }
    for (unsigned i = 0; i < ADSB_MAX_AIRCRAFT; ++i) {
        const adsb_aircraft_t *a = &tracker->aircraft[i];
        adsb_announcement_state_t *state = &announcer->states[i];
        // A reused slot may hold another aircraft or a new track for the same aircraft
        if (state->icao != a->icao || state->track_first_seen_ms != a->first_seen_ms) {
            memset(state, 0, sizeof(*state));
            state->icao = a->icao;
            state->track_first_seen_ms = a->first_seen_ms;
        }
        if (state->announced || !adsb_aircraft_visible(a, now_ms)) continue;
        if (adsb_relative(receiver_lat, receiver_lon, a->latitude, a->longitude).distance_mi > range_mi)
            continue;
        // Start the grace period when the track first becomes visible in range
        if (!state->pending) {
            state->pending = true;
            state->discovered_ms = now_ms;
        }
        // Give separate position and identification messages time to supply the callsign and altitude
        bool complete = a->callsign[0] && a->category_type && a->altitude_valid;
        if (!complete && now_ms-state->discovered_ms < ADSB_ANNOUNCE_GRACE_MS) continue;
        // Copy the aircraft data into a message that can be queued for playback
        adsb_announcement_t message = {.icao=a->icao, .category_type=a->category_type,
            .category=a->category, .altitude_ft=a->altitude_ft, .altitude_valid=a->altitude_valid};
        memcpy(message.callsign, a->callsign, sizeof(message.callsign));
        // Mark the track announced only if the audio player accepts the job
        // A full queue leaves the discovery pending for a later poll
        if (submit(context, &message)) state->announced = true;
    }
}

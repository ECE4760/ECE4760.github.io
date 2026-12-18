/*
ADS B packet and position decoder

Validates incoming frames and keeps the latest position identification and trail for each aircraft
*/

#include "adsb_decoder.h"

#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846
// The CPR coordinates each use seventeen bits and an even and odd pair must arrive close together
#define CPR_SCALE 131072.0
#define CPR_WINDOW_MS 10000u

// Read within one datagram and skip nested values without treating their keys as packet fields
typedef struct { const char *p, *end; } json_reader_t;

// Advance past whitespace without reading past the end of the datagram
static void whitespace(json_reader_t *r) {
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\n' ||
           *r->p == '\r' || *r->p == '\t')) ++r->p;
}

// Return the value of one hexadecimal digit or reject it
static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Find the bounds of a JSON string and check escapes without allocating memory
static bool string(json_reader_t *r, const char **start, size_t *size, bool *escaped) {
    if (r->p == r->end || *r->p++ != '"') return false;
    *start = r->p;
    *escaped = false;
    while (r->p < r->end) {
        unsigned char c = (unsigned char)*r->p++;
        if (c == '"') { *size = (size_t)(r->p - *start - 1); return true; }
        if (c < 32) return false;
        if (c == '\\') {
            *escaped = true;
            if (r->p == r->end) return false;
            char e = *r->p++;
            if (e == 'u') {
                for (int i = 0; i < 4; ++i)
                    if (r->p == r->end || hex_digit(*r->p++) < 0) return false;
            } else if (!e || !strchr("\"\\/bfnrt", e)) return false;
        }
    }
    return false;
}

// Read an unsigned decimal timestamp or sequence number and reject overflow
static bool integer(json_reader_t *r, uint64_t *out) {
    const char *start = r->p;
    uint64_t value = 0;
    while (r->p < r->end && *r->p >= '0' && *r->p <= '9') {
        unsigned digit = (unsigned)(*r->p++ - '0');
        if (value > (UINT64_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (r->p == start || (r->p - start > 1 && *start == '0')) return false;
    *out = value;
    return true;
}

// Skip unknown JSON fields by walking their values to a limited nesting depth
static bool skip_value(json_reader_t *r, unsigned depth) {
    if (depth > 6 || r->p == r->end) return false;
    if (*r->p == '"') {
        const char *s; size_t n; bool e;
        return string(r, &s, &n, &e);
    }
    if (*r->p == '{' || *r->p == '[') {
        bool object = *r->p++ == '{';
        char closing = object ? '}' : ']';
        whitespace(r);
        if (r->p < r->end && *r->p == closing) { ++r->p; return true; }
        for (;;) {
            if (object) {
                const char *s; size_t n; bool e;
                if (!string(r, &s, &n, &e)) return false;
                whitespace(r);
                if (r->p == r->end || *r->p++ != ':') return false;
                whitespace(r);
            }
            if (!skip_value(r, depth + 1)) return false;
            whitespace(r);
            if (r->p == r->end) return false;
            char c = *r->p++;
            if (c == closing) return true;
            if (c != ',') return false;
            whitespace(r);
        }
    }
    const char *literals[] = {"true", "false", "null"};
    for (unsigned i = 0; i < 3; ++i) {
        size_t n = strlen(literals[i]);
        if ((size_t)(r->end - r->p) >= n && !memcmp(r->p, literals[i], n)) {
            r->p += n;
            return true;
        }
    }
    // Skip a valid JSON number including a sign fraction or exponent when present
    if (*r->p == '-') ++r->p;
    if (r->p == r->end) return false;
    if (*r->p == '0') ++r->p;
    else {
        if (*r->p < '1' || *r->p > '9') return false;
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9') ++r->p;
    }
    if (r->p < r->end && *r->p == '.') {
        const char *start = ++r->p;
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9') ++r->p;
        if (start == r->p) return false;
    }
    if (r->p < r->end && (*r->p == 'e' || *r->p == 'E')) {
        ++r->p;
        if (r->p < r->end && (*r->p == '+' || *r->p == '-')) ++r->p;
        const char *start = r->p;
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9') ++r->p;
        if (start == r->p) return false;
    }
    return true;
}

// Read frame and receive time from the root object and accept an optional sequence number
bool adsb_parse_packet(const char *json, size_t size, adsb_packet_t *out) {
    if (!json || !out || size == 0 || size > 512) return false;
    json_reader_t r = {json, json + size};
    memset(out, 0, sizeof(*out));
    bool frame_found = false, time_found = false;
    whitespace(&r);
    if (r.p == r.end || *r.p++ != '{') return false;
    for (;;) {
        const char *key; size_t n; bool escaped;
        whitespace(&r);
        if (!string(&r, &key, &n, &escaped) || escaped) return false;
        whitespace(&r);
        if (r.p == r.end || *r.p++ != ':') return false;
        whitespace(&r);
        if (n == 5 && !memcmp(key, "frame", 5)) {
            const char *hex; size_t length; bool e;
            if (frame_found || !string(&r, &hex, &length, &e) || e || length != 28) return false;
            // Convert the 28 hexadecimal characters to the fourteen transmitted bytes
            for (unsigned i = 0; i < 14; ++i) {
                int hi = hex_digit(hex[2*i]), lo = hex_digit(hex[2*i+1]);
                if (hi < 0 || lo < 0) return false;
                out->bytes[i] = (unsigned char)((hi << 4) | lo);
            }
            frame_found = true;
        } else if (n == 5 && !memcmp(key, "rx_ms", 5)) {
            if (time_found || !integer(&r, &out->source_ms)) return false;
            time_found = true;
        } else if (n == 3 && !memcmp(key, "seq", 3)) {
            if (out->has_sequence || !integer(&r, &out->sequence)) return false;
            out->has_sequence = true;
        } else if (!skip_value(&r, 0)) return false;
        whitespace(&r);
        if (r.p == r.end) return false;
        char c = *r.p++;
        if (c == '}') break;
        if (c != ',') return false;
    }
    whitespace(&r);
    return r.p == r.end && frame_found && time_found;
}

void adsb_tracker_init(adsb_tracker_t *t) { memset(t, 0, sizeof(*t)); }

// Clear tracks and source timing while keeping the running receive counters
// The generation tells the announcer that its earlier discoveries are stale
void adsb_tracker_clear_aircraft(adsb_tracker_t *t) {
    ++t->generation;
    memset(t->aircraft, 0, sizeof(t->aircraft));
    t->source_valid = false;
    t->latest_source_ms = t->latest_sequence = 0;
    t->source_id = 0;
}

static uint64_t difference(uint64_t a, uint64_t b) { return a > b ? a-b : b-a; }

// Release a slot when its aircraft has stopped sending supported messages
void adsb_tracker_prune(adsb_tracker_t *t, uint64_t now_ms) {
    for (unsigned i = 0; i < ADSB_MAX_AIRCRAFT; ++i) {
        adsb_aircraft_t *a = &t->aircraft[i];
        if (a->icao && now_ms >= a->last_seen_ms && now_ms-a->last_seen_ms > ADSB_TRACK_TTL_MS)
            memset(a, 0, sizeof(*a));
    }
}

// Show a track only while its decoded position is fresh on the Pico clock
bool adsb_aircraft_visible(const adsb_aircraft_t *a, uint64_t now_ms) {
    return a->icao && a->position_valid && now_ms >= a->position_ms &&
           now_ms-a->position_ms <= ADSB_POSITION_TTL_MS;
}

// Divide the full 112 bits by the Mode S polynomial and check for a zero remainder
static bool crc_valid(const unsigned char *frame) {
    uint32_t remainder = 0;
    for (unsigned i = 0; i < 14; ++i)
        for (int bit = 7; bit >= 0; --bit) {
            remainder = (remainder << 1) | ((frame[i] >> bit) & 1u);
            if (remainder & 0x1000000u) remainder ^= 0x1fff409u;
        }
    return remainder == 0;
}

// Find the number of CPR longitude zones at this latitude
static int zones(double lat) {
    lat = fabs(lat);
    if (lat >= 87) return lat == 87 ? 2 : 1;
    double cosine = cos(lat * PI / 180);
    int nl = (int)floor(2 * PI / acos(1 - (1 - cos(PI/30)) / (cosine*cosine)));
    return nl > 59 ? 59 : nl;
}

// Use a nonnegative remainder when resolving the CPR grid cells
static int modulo(int value, int divisor) {
    int r = value % divisor;
    return r < 0 ? r + divisor : r;
}

// Save recent trail points at a limited rate using a fixed circular buffer
static void record_position(adsb_aircraft_t *a, double latitude, double longitude,
                            uint64_t source_ms, uint64_t arrival_ms) {
    if (a->position_valid) {
        uint64_t gap = source_ms-a->position_source_ms;
        double distance = adsb_relative(a->latitude, a->longitude, latitude, longitude).distance_mi;
        // Start a new trail after a long gap or an implausible jump
        // Allow a small distance for CPR rounding when reports are close together
        if (gap > ADSB_POSITION_TTL_MS || arrival_ms < a->position_ms ||
            arrival_ms-a->position_ms > ADSB_POSITION_TTL_MS ||
            distance > 1200.0*(double)gap/3600000.0+0.05) {
            a->history_start = a->history_count = 0;
        }
    }
    // Remove expired trail points using both the sender and Pico time limits
    while (a->history_count) {
        const adsb_track_point_t *oldest = &a->history[a->history_start];
        if (source_ms-oldest->source_ms <= ADSB_HISTORY_TTL_MS &&
            arrival_ms >= oldest->arrival_ms && arrival_ms-oldest->arrival_ms <= ADSB_HISTORY_TTL_MS) break;
        a->history_start = (a->history_start+1)%ADSB_HISTORY_CAPACITY;
        --a->history_count;
    }
    if (a->history_count) {
        unsigned last = (a->history_start+a->history_count-1)%ADSB_HISTORY_CAPACITY;
        // Space out saved points so the short history can hold more of the trail
        if (source_ms-a->history[last].source_ms < ADSB_HISTORY_INTERVAL_MS) return;
    }
    if (a->history_count == ADSB_HISTORY_CAPACITY) {
        a->history_start = (a->history_start+1)%ADSB_HISTORY_CAPACITY;
        --a->history_count;
    }
    unsigned next = (a->history_start+a->history_count++)%ADSB_HISTORY_CAPACITY;
    a->history[next] = (adsb_track_point_t){(float)latitude, (float)longitude, source_ms, arrival_ms};
}

// Store the newest report of each parity and use a recent pair to resolve position
static void update_position(adsb_tracker_t *t, adsb_aircraft_t *a, uint64_t me,
                            uint64_t source_ms, uint64_t arrival_ms) {
    unsigned parity = (unsigned)((me >> 34) & 1u);
    adsb_cpr_t *report = &a->cpr[parity];
    if (report->valid && source_ms <= report->source_ms) return;
    unsigned altitude = (unsigned)((me >> 36) & 0xfffu);
    // Read the latitude and longitude fractions and decode altitude when its quantization bit is set
    *report = (adsb_cpr_t){
        .valid = true,
        .lat = ((me >> 17) & 0x1ffffu) / CPR_SCALE,
        .lon = (me & 0x1ffffu) / CPR_SCALE,
        .source_ms = source_ms, .arrival_ms = arrival_ms,
        .altitude_valid = (altitude & 0x10u) != 0,
        .altitude_ft = (int)(((altitude & 0xfe0u) >> 1) | (altitude & 0xfu))*25 - 1000
    };
    // Both reports must agree in time on the sender and Pico clocks
    const adsb_cpr_t *even = &a->cpr[0], *odd = &a->cpr[1];
    if (!even->valid || !odd->valid ||
        difference(even->source_ms, odd->source_ms) > CPR_WINDOW_MS ||
        difference(even->arrival_ms, odd->arrival_ms) > CPR_WINDOW_MS) return;
    // Recover latitude from the different north south spacing of the even and odd grids
    int j = (int)floor(59*even->lat - 60*odd->lat + 0.5);
    double lat_even = 6*(modulo(j, 60)+even->lat);
    double lat_odd = (360.0/59)*(modulo(j, 59)+odd->lat);
    if (lat_even >= 270) lat_even -= 360;
    if (lat_odd >= 270) lat_odd -= 360;
    if (fabs(lat_even) > 90 || fabs(lat_odd) > 90 || zones(lat_even) != zones(lat_odd)) return;
    // Use the more recent parity to recover longitude and choose the reported position and altitude
    bool use_odd = odd->source_ms > even->source_ms;
    const adsb_cpr_t *newest = use_odd ? odd : even;
    if (a->position_valid && newest->source_ms <= a->position_source_ms) return;
    int nl = zones(lat_even), ni = nl - (int)use_odd;
    if (ni < 1) ni = 1;
    int m = (int)floor(even->lon*(nl-1) - odd->lon*nl + 0.5);
    double lon = (360.0/ni)*(modulo(m, ni)+newest->lon);
    record_position(a, use_odd ? lat_odd : lat_even, lon >= 180 ? lon-360 : lon,
                    newest->source_ms, newest->arrival_ms);
    a->latitude = use_odd ? lat_odd : lat_even;
    a->longitude = lon >= 180 ? lon - 360 : lon;
    a->altitude_valid = newest->altitude_valid;
    a->altitude_ft = newest->altitude_ft;
    a->position_valid = true;
    a->position_source_ms = newest->source_ms;
    a->position_ms = newest->arrival_ms;
    ++t->positions;
}

bool adsb_tracker_receive(adsb_tracker_t *t, const char *json, size_t size, uint64_t arrival_ms) {
    return adsb_tracker_receive_from(t, json, size, arrival_ms, 0);
}

// Validate the envelope and Mode S frame before updating an aircraft slot
bool adsb_tracker_receive_from(adsb_tracker_t *t, const char *json, size_t size,
                              uint64_t arrival_ms, uint64_t source_id) {
    adsb_packet_t p;
    if (!adsb_parse_packet(json, size, &p)) { ++t->bad_packets; return false; }
    if (!crc_valid(p.bytes)) { ++t->bad_crc; return false; }
    // Accept DF17 aircraft identification and barometric airborne position type codes
    unsigned type = p.bytes[4] >> 3;
    if (p.bytes[0] >> 3 != 17 || !((type >= 1 && type <= 4) || (type >= 9 && type <= 18))) {
        ++t->unsupported;
        return false;
    }
    uint32_t icao = ((uint32_t)p.bytes[1]<<16) | ((uint32_t)p.bytes[2]<<8) | p.bytes[3];
    if (!icao) { ++t->bad_packets; return false; }
    if (t->source_valid && t->source_id != source_id) adsb_tracker_clear_aircraft(t);
    // A replay can reset its sequence and clock without changing its UDP socket
    // Ordinary frames that arrive out of order are handled within each aircraft slot
    if (t->source_valid && p.has_sequence && p.sequence == 1 && t->latest_sequence > 1 &&
        p.source_ms <= t->latest_source_ms)
        adsb_tracker_clear_aircraft(t);
    t->source_valid = true;
    t->source_id = source_id;
    if (p.source_ms > t->latest_source_ms) t->latest_source_ms = p.source_ms;
    if (p.has_sequence && p.sequence > t->latest_sequence) t->latest_sequence = p.sequence;
    ++t->valid_frames;
    adsb_tracker_prune(t, arrival_ms);
    // Find the same aircraft by ICAO address or reuse a free slot or the oldest slot
    adsb_aircraft_t *a = NULL, *vacant = NULL, *oldest = &t->aircraft[0];
    for (unsigned i = 0; i < ADSB_MAX_AIRCRAFT; ++i) {
        adsb_aircraft_t *slot = &t->aircraft[i];
        if (slot->icao == icao) { a = slot; break; }
        if (!slot->icao && !vacant) vacant = slot;
        if (slot->last_seen_ms < oldest->last_seen_ms) oldest = slot;
    }
    if (!a) {
        a = vacant ? vacant : oldest;
        if (a->icao) ++t->evictions;
        memset(a, 0, sizeof(*a));
        a->icao = icao;
        a->first_seen_ms = arrival_ms;
    }
    a->last_seen_ms = arrival_ms;
    // Collect the seven payload bytes into one value for extracting fields
    uint64_t me = 0;
    for (unsigned i = 4; i < 11; ++i) me = (me << 8) | p.bytes[i];
    if (type <= 4) {
        if (p.source_ms < a->identification_ms) return true;
        // Read the eight six bit callsign characters and turn unsupported symbols into spaces
        static const char alphabet[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";
        for (unsigned i = 0; i < 8; ++i) {
            char c = alphabet[(me >> (42-6*i)) & 63u];
            a->callsign[i] = c == '#' ? ' ' : c;
        }
        a->callsign[8] = 0;
        for (int i = 7; i >= 0 && a->callsign[i] == ' '; --i) a->callsign[i] = 0;
        a->category_type = (uint8_t)type;
        a->category = (uint8_t)((me >> 48) & 7u);
        a->identification_ms = p.source_ms;
    } else update_position(t, a, me, p.source_ms, arrival_ms);
    return true;
}

// Return great circle distance and bearing with east and north offsets in statute miles
adsb_relative_t adsb_relative(double receiver_lat, double receiver_lon,
                             double aircraft_lat, double aircraft_lon) {
    double a = receiver_lat*PI/180, b = aircraft_lat*PI/180;
    double delta_lat = b-a, delta_lon = (aircraft_lon-receiver_lon)*PI/180;
    double h = sin(delta_lat/2)*sin(delta_lat/2) + cos(a)*cos(b)*sin(delta_lon/2)*sin(delta_lon/2);
    if (h < 0) h = 0;
    if (h > 1) h = 1;
    double distance = 3958.76 * 2*atan2(sqrt(h), sqrt(1-h));
    double bearing = atan2(sin(delta_lon)*cos(b), cos(a)*sin(b)-sin(a)*cos(b)*cos(delta_lon));
    double degrees = bearing*180/PI;
    if (degrees < 0) degrees += 360;
    return (adsb_relative_t){ distance, degrees, distance*sin(bearing), distance*cos(bearing) };
}

// Return a saved trail point only while it remains inside both history time windows
const adsb_track_point_t *adsb_history_point(const adsb_aircraft_t *a,
                                          unsigned index, uint64_t now) {
    if (index >= a->history_count) return NULL;
    const adsb_track_point_t *p = &a->history[(a->history_start+index)%ADSB_HISTORY_CAPACITY];
    if (now < p->arrival_ms || now-p->arrival_ms > ADSB_HISTORY_TTL_MS ||
        a->position_source_ms < p->source_ms ||
        a->position_source_ms-p->source_ms > ADSB_HISTORY_TTL_MS) return NULL;
    return p;
}

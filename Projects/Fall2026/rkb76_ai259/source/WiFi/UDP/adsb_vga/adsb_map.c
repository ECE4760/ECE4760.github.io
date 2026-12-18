/*
Flight tracker display

Draws the radar or offline map with the aircraft list settings and recent trails
*/

#include "adsb_map.h"
#include "adsb_basemap.h"
#include "vga16_graphics_v3.h"
#include "voice_phrase.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define CENTER_X ADSB_PLOT_CENTER_X
#define CENTER_Y ADSB_PLOT_CENTER_Y
#define RADIUS ADSB_PLOT_RADIUS
// The aircraft table and settings share the right side of the display
#define TABLE_X 434
#define TABLE_ROWS 10
#define TRAIL_COLOR WHITE

typedef struct {
    const adsb_aircraft_t *a;
    adsb_relative_t relative;
} row_t;

// Reuse a fixed array for the filtered aircraft list and their positions relative to the receiver
static row_t rows[ADSB_MAX_AIRCRAFT];

typedef struct { int x, y, w, h; } label_box_t;

// Check whether a label would cover an area already reserved on the display
static bool overlap(label_box_t a, label_box_t b) {
    return a.x < b.x+b.w && b.x < a.x+a.w && a.y < b.y+b.h && b.y < a.y+a.h;
}

// Format one text line and align its start to an even pixel for the packed VGA font renderer
static void text(int x, int y, int color, const char *format, ...) {
    char buffer[80];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    drawTextGLCD((short)(x & ~1), (short)y, buffer, (char)color, BLACK);
}

// Use the same altitude thresholds for markers and aircraft details
static int altitude_color(const adsb_aircraft_t *a) {
    if (!a->altitude_valid) return WHITE;
    if (a->altitude_ft < 10000) return GREEN;
    if (a->altitude_ft < 25000) return CYAN;
    return YELLOW;
}

// Draw the border used to highlight the selected aircraft or setting
static void outline(int x, int y, int w, int h, int color) {
    drawHLine(x, y, w, (char)color);
    drawHLine(x, y+h-1, w, (char)color);
    drawLine((short)x, (short)y, (short)x, (short)(y+h-1), (char)color);
    drawLine((short)(x+w-1), (short)y, (short)(x+w-1), (short)(y+h-1), (char)color);
}

// Use the same category mapping as the spoken announcement
static const char *category_name(const adsb_aircraft_t *a) {
    switch (voice_category_token(a->category_type, a->category)) {
    case VOICE_LIGHT: return "Light";
    case VOICE_MEDIUM_ONE: return "Medium 1";
    case VOICE_MEDIUM_TWO: return "Medium 2";
    case VOICE_HIGH_VORTEX: return "High vortex";
    case VOICE_HEAVY: return "Heavy";
    case VOICE_HIGH_PERFORMANCE: return "High performance";
    case VOICE_ROTORCRAFT: return "Rotorcraft";
    case VOICE_GLIDER: return "Glider";
    case VOICE_LIGHTER_THAN_AIR: return "Lighter than air";
    case VOICE_PARACHUTIST: return "Parachutist";
    case VOICE_ULTRALIGHT: return "Ultralight";
    case VOICE_UNMANNED: return "Unmanned";
    case VOICE_SPACE_VEHICLE: return "Space vehicle";
    case VOICE_SURFACE_EMERGENCY: return "Surface emergency";
    case VOICE_SURFACE_SERVICE: return "Surface service";
    case VOICE_GROUND_OBSTRUCTION: return "Ground obstruction";
    default: return "Unknown";
    }
}

// Show the callsign when received or use the ICAO address as a fallback
static void aircraft_name(const adsb_aircraft_t *a, char name[9]) {
    if (a->callsign[0]) snprintf(name, 9, "%s", a->callsign);
    else snprintf(name, 9, "%06lX", (unsigned long)a->icao);
}

// Gather fresh aircraft in range and count stale or out of range tracks separately
static unsigned collect_rows(const adsb_tracker_t *t, const adsb_map_config_t *c, uint64_t now, unsigned *waiting, unsigned *outside) {
    unsigned count = 0;
    *waiting = *outside = 0;
    for (unsigned i = 0; i < ADSB_MAX_AIRCRAFT; ++i) {
        const adsb_aircraft_t *a = &t->aircraft[i];
        if (!a->icao) continue;
        if (!adsb_aircraft_visible(a, now)) { ++*waiting; continue; }
        adsb_relative_t relative = adsb_relative(c->latitude, c->longitude, a->latitude, a->longitude);
        if (relative.distance_mi > c->range_mi) { ++*outside; continue; }
        // Insert each valid aircraft in distance order while collecting the visible rows
        unsigned n = count++;
        while (n && rows[n-1].relative.distance_mi > relative.distance_mi) {
            rows[n] = rows[n-1]; --n;
        }
        rows[n] = (row_t){a, relative};
    }
    return count;
}

// Keep the selection attached to the same ICAO address when rows change order
void adsb_map_select(const adsb_tracker_t *t, adsb_map_config_t *c, uint64_t now, int steps) {
    unsigned waiting, outside;
    unsigned count = collect_rows(t, c, now, &waiting, &outside);
    if (!count) {
        c->selected_icao = 0;
        c->selected_index = 0;
        c->list_top = 0;
        c->details = false;
        return;
    }
    int index = -1;
    for (unsigned i = 0; i < count; ++i)
        if (rows[i].a->icao == c->selected_icao) { index = (int)i; break; }
    if (index < 0) {
        // Keep the old row position if the selected aircraft is no longer visible
        if (c->selected_icao) c->details = false;
        index = c->selected_index < count ? (int)c->selected_index : (int)count-1;
    }
    int64_t next = (int64_t)index+steps;
    index = next < 0 ? 0 : next >= count ? (int)count-1 : (int)next;
    c->selected_icao = rows[index].a->icao;
    c->selected_index = (unsigned)index;
    // Move the list window just far enough to keep the selected row visible
    if (c->selected_index < c->list_top){ c->list_top = c->selected_index; }
    if (c->selected_index >= c->list_top+TABLE_ROWS){ c->list_top = c->selected_index-TABLE_ROWS+1; }
    unsigned max_top = 0;
    if (count > TABLE_ROWS) { max_top = count - TABLE_ROWS; }
    if (c->list_top > max_top){ c->list_top = max_top; }
}

// Show the selected aircraft details with ages measured using time on the Pico
static void draw_details(const row_t *row, uint64_t now) {
    const adsb_aircraft_t *a = row->a;
    int color = altitude_color(a);
    char name[9];
    aircraft_name(a, name);
    text(TABLE_X, 38, CYAN, "SELECTED AIRCRAFT");
    drawHLine(TABLE_X, 50, 198, DARK_GREEN);
    text(TABLE_X, 60, color, "%s", name);
    text(TABLE_X, 80, WHITE, "ICAO      %06lX", (unsigned long)a->icao);
    text(TABLE_X, 96, WHITE, "CALLSIGN  %s", a->callsign[0] ? a->callsign : "(not received)");
    text(TABLE_X, 112, WHITE, "CATEGORY  %s", category_name(a));
    if (a->altitude_valid) text(TABLE_X, 128, color, "ALTITUDE  %d ft", a->altitude_ft);
    else text(TABLE_X, 128, color, "ALTITUDE  unavailable");
    text(TABLE_X, 144, WHITE, "DISTANCE  %.1f mi", row->relative.distance_mi);
    text(TABLE_X, 160, WHITE, "BEARING   %03.0f deg", row->relative.bearing_deg);
    text(TABLE_X, 176, WHITE, "LAT       %.5f", a->latitude);
    text(TABLE_X, 192, WHITE, "LON       %.5f", a->longitude);
    text(TABLE_X, 208, WHITE, "POS AGE   %lu s", (unsigned long)((now-a->position_ms)/1000));
    text(TABLE_X, 224, WHITE, "LAST MSG  %lu s ago", (unsigned long)((now-a->last_seen_ms)/1000));
    unsigned long tracked = (unsigned long)((now-a->first_seen_ms)/1000);
    text(TABLE_X, 240, WHITE, "TRACKED   %lum %02lus", tracked/60, tracked%60);
}

// Show saved settings and display the current draft separately while the knob edits it
static void draw_settings(const adsb_map_config_t *config) {
    const adsb_controls_t *ui = &config->controls;
    const char *names[] = {"Range", "Volume", "Announcements", "Past trails", "Display mode", "Back to aircraft"};
    text(TABLE_X, 38, CYAN, "SETTINGS");
    drawHLine(TABLE_X, 54, 198, DARK_GREEN);
    for (int row = ADSB_SETTING_RANGE; row <= ADSB_SETTING_BACK; ++row) {
        int y = 80+row*30;
        bool editing = ui->editing && ui->row == (adsb_setting_t)row;
        if (ui->row == (adsb_setting_t)row && !ui->editing)
            outline(TABLE_X-4, y-7, 202, 26, WHITE);
        text(TABLE_X, y, WHITE, "%s", names[row]);
        if (row == ADSB_SETTING_BACK) continue;
        char value[20];
        if (row == ADSB_SETTING_RANGE)
            snprintf(value, sizeof(value), "%.0f mi", editing ? ui->pending_value : config->range_mi);
        else if (row == ADSB_SETTING_VOLUME)
            snprintf(value, sizeof(value), "%u%%", editing ? (unsigned)ui->pending_value : ui->volume);
        else if (row == ADSB_SETTING_DISPLAY_MODE)
            snprintf(value, sizeof(value), "%s", (editing ? ui->pending_value != 0 : ui->map_mode) ? "Map" : "Radar");
        else {
            bool enabled = row == ADSB_SETTING_ANNOUNCEMENTS ? ui->announcements_enabled : ui->trajectories_enabled;
            snprintf(value, sizeof(value), "%s", (editing ? ui->pending_value != 0 : enabled) ? "On" : "Off");
        }
        if (editing) {
            outline(TABLE_X+90, y-7, 108, 26, CYAN);
            text(TABLE_X+94, y, CYAN, "< %s >", value);
        } else text(TABLE_X+106, y, WHITE, "%s", value);
    }
}

// Clip trails to the plot circle before drawing so long segments stay out of the sidebar
static void trajectory_segment(double x0, double y0, double x1, double y1,
                               int color) {
    double dx = x1-x0, dy = y1-y0;
    double x = x0-CENTER_X, y = y0-CENTER_Y;
    double a = dx*dx+dy*dy;
    if (!isfinite(a) || a < 1e-12) return;
    // Solve for the intersections of the trail segment with the plot circle
    double b = 2*(x*dx+y*dy), c = x*x+y*y-RADIUS*RADIUS;
    double discriminant = b*b-4*a*c;
    if (!isfinite(discriminant) || discriminant < 0) return;
    double root = sqrt(discriminant);
    double start = fmax(0, (-b-root)/(2*a));
    double end = fmin(1, (-b+root)/(2*a));
    if (end <= start) return;
    double sx = x0+start*dx, sy = y0+start*dy;
    dx *= end-start;
    dy *= end-start;
    // Step along the clipped segment and check each rounded pixel against the circle
    int count = (int)ceil(fmax(fabs(dx), fabs(dy)));
    if (count < 1) return;
    for (int i = 0; i <= count; ++i) {
        int px = (int)lround(sx+dx*i/count), py = (int)lround(sy+dy*i/count);
        int rx = px-CENTER_X, ry = py-CENTER_Y;
        if (rx*rx+ry*ry <= RADIUS*RADIUS) drawPixel((short)px, (short)py, (char)color);
    }
}

// Project the point into screen pixels with north above the receiver
static adsb_relative_t plot_point(const adsb_map_config_t *c, double latitude, double longitude) {
    adsb_relative_t point = adsb_relative(c->latitude, c->longitude, latitude, longitude);
    point.east_mi = CENTER_X+point.east_mi*RADIUS/c->range_mi;
    point.north_mi = CENTER_Y-point.north_mi*RADIUS/c->range_mi;
    return point;
}

// Project each valid history point using the current view and connect the trail to the latest fix
static void draw_trajectory(const row_t *row, const adsb_map_config_t *c, uint64_t now) {
    const adsb_aircraft_t *a = row->a;
    double last_x = 0, last_y = 0;
    bool have_previous = false;
    for (unsigned i = 0; i < a->history_count; ++i) {
        const adsb_track_point_t *p = adsb_history_point(a, i, now);
        // Break the line at missing history instead of joining unrelated points across a gap
        if (!p) { have_previous = false; continue; }
        adsb_relative_t point = plot_point(c, p->latitude, p->longitude);
        if (have_previous)
            trajectory_segment(last_x, last_y, point.east_mi, point.north_mi, TRAIL_COLOR);
        last_x = point.east_mi;
        last_y = point.north_mi;
        have_previous = true;
    }
    double x = CENTER_X+row->relative.east_mi*RADIUS/c->range_mi;
    double y = CENTER_Y-row->relative.north_mi*RADIUS/c->range_mi;
    if (have_previous) trajectory_segment(last_x, last_y, x, y, TRAIL_COLOR);
}

// Draw a complete frame in the back buffer for the main loop to publish
void adsb_map_draw(const adsb_tracker_t *t, const adsb_map_config_t *c, uint64_t now) {
    static label_box_t occupied[2*ADSB_MAX_AIRCRAFT+8];
    unsigned occupied_count = 0;
    unsigned waiting, outside;
    unsigned count = collect_rows(t, c, now, &waiting, &outside);
    const row_t *selected = NULL;
    for (unsigned i = 0; i < count; ++i)
        if (c->selected_icao && rows[i].a->icao == c->selected_icao) selected = &rows[i];

    clearLowFrame(0, BLACK);
    // Fall back to radar rings when there is no offline map for the current view
    bool map_mode = c->controls.map_mode && adsb_basemap_draw(c->latitude, c->longitude, c->range_mi);
    drawHLine(8, 28, 624, DARK_GREEN);
    text(12, 36, WHITE, "RX %.4f, %.4f%s", c->latitude, c->longitude,
         c->controls.map_mode && !map_mode ? " | MAP UNAVAILABLE" : "");
    text(CENTER_X-2, CENTER_Y-RADIUS-15, GREEN, "N");
    text(CENTER_X-2, CENTER_Y+RADIUS+8, GREEN, "S");
    text(4, CENTER_Y-3, GREEN, "W");
    text(CENTER_X+RADIUS+7, CENTER_Y-3, GREEN, "E");
    for (int ring = 1; ring <= 4; ++ring) {
        if (map_mode && ring < 4) continue;
        int radius = RADIUS*ring/4;
        drawCircle(CENTER_X, CENTER_Y, (short)radius, DARK_GREEN);
        text(CENTER_X+6, CENTER_Y-radius+3, MED_GREEN, "%.0f mi", c->range_mi*ring/4);
        occupied[occupied_count++] = (label_box_t){CENTER_X+6, CENTER_Y-radius+2, 48, 10};
    }
    if (!map_mode) {
        drawLine(CENTER_X-RADIUS, CENTER_Y, CENTER_X+RADIUS, CENTER_Y, DARK_GREEN);
        drawLine(CENTER_X, CENTER_Y-RADIUS, CENTER_X, CENTER_Y+RADIUS, DARK_GREEN);
    }
    drawLine(CENTER_X-6, CENTER_Y, CENTER_X+6, CENTER_Y, WHITE);
    drawLine(CENTER_X, CENTER_Y-6, CENTER_X, CENTER_Y+6, WHITE);
    occupied[occupied_count++] = (label_box_t){CENTER_X-7, CENTER_Y-7, 15, 15};
    drawLine(424, 34, 424, 454, DARK_GREEN);

    // Use the sidebar for settings or details or the scrollable aircraft list
    bool settings = c->controls.open;
    bool details = c->details && selected;
    if (settings) draw_settings(c);
    else if (details) draw_details(selected, now);
    else {
        text(TABLE_X, 38, CYAN, "%u AIRCRAFT IN RANGE", count);
        text(TABLE_X, 54, WHITE, "CALLSIGN  ALT FT    MI  AGE");
        drawHLine(TABLE_X, 66, 198, DARK_GREEN);
    }
    if (c->controls.trajectories_enabled) {
        static const char history_legend[] = "Solid: past 60s";
        for (unsigned i = 0; i < count; ++i) draw_trajectory(&rows[i], c, now);
        text(12, 58, TRAIL_COLOR, "%s", history_legend);
        occupied[occupied_count++] = (label_box_t){12, 58, (int)(sizeof(history_legend)-1)*6, 8};
        // Draw the receiver cross again in case a trail crossed it
        drawLine(CENTER_X-6, CENTER_Y, CENTER_X+6, CENTER_Y, WHITE);
        drawLine(CENTER_X, CENTER_Y-6, CENTER_X, CENTER_Y+6, WHITE);
    }
    // Reserve space around every aircraft marker before placing callsign labels
    for (unsigned i = 0; i < count; ++i) {
        int x = CENTER_X + (int)lround(rows[i].relative.east_mi*RADIUS/c->range_mi);
        int y = CENTER_Y - (int)lround(rows[i].relative.north_mi*RADIUS/c->range_mi);
        occupied[occupied_count++] = (label_box_t){x-5, y-5, 11, 11};
    }
    for (unsigned i = 0; i < count; ++i) {
        const adsb_aircraft_t *a = rows[i].a;
        int color = altitude_color(a);
        int x = CENTER_X + (int)lround(rows[i].relative.east_mi*RADIUS/c->range_mi);
        int y = CENTER_Y - (int)lround(rows[i].relative.north_mi*RADIUS/c->range_mi);
        // Use a diamond because a position report does not give the aircraft heading
        drawLine(x, y-4, x+4, y, (char)color);
        drawLine(x+4, y, x, y+4, (char)color);
        drawLine(x, y+4, x-4, y, (char)color);
        drawLine(x-4, y, x, y-4, (char)color);

        if (&rows[i] == selected){
            drawCircle((short)x, (short)y, 8, WHITE);
        }

        char name[9];
        aircraft_name(a, name);
        int width = (int)strlen(name)*6;
        // Try nearby label positions in order and keep the first one that fits without overlap
        const int offsets[][2] = {{8,-12}, {-width-8,-12}, {8,7}, {-width-8,7},
                                  {8,-24}, {-width-8,-24}, {8,19}, {-width-8,19}};
        for (unsigned candidate = 0; candidate < sizeof(offsets)/sizeof(offsets[0]); ++candidate) {
            label_box_t box = {x+offsets[candidate][0], y+offsets[candidate][1], width+2, 9};
            box.x &= ~1;
            if (box.x < 10 || box.x+box.w > 418 || box.y < 56 || box.y+box.h > 444) continue;
            bool available = true;
            for (unsigned j = 0; j < occupied_count; ++j)
                if (overlap(box, occupied[j])) { available = false; break; }
            if (available) {
                text(box.x, box.y, color, "%s", name);
                occupied[occupied_count++] = box;
                break;
            }
        }
        // Only draw sidebar rows in the current window even though every visible aircraft is plotted
        if (!settings && !details && i >= c->list_top && i < c->list_top+TABLE_ROWS) {
            char altitude[12];
            if (a->altitude_valid) snprintf(altitude, sizeof(altitude), "%d", a->altitude_ft);
            else snprintf(altitude, sizeof(altitude), "---");
            int line_y = 76+(int)(i-c->list_top)*25;
            if (&rows[i] == selected) outline(TABLE_X-4, line_y-3, 202, 23, WHITE);
            text(TABLE_X, line_y, color, "%-8s %6s %5.1f %2lus", name, altitude,
                 rows[i].relative.distance_mi, (unsigned long)((now-a->position_ms)/1000));
            text(TABLE_X, line_y+10, MED_GREEN, "%06lX   BRG %03.0f deg", (unsigned long)a->icao,
                 rows[i].relative.bearing_deg);
        }
    }
    if (!settings && !count) {
        text(TABLE_X, 86, WHITE, "WAITING FOR POSITIONS");
    }
    if (!settings && !details && count > TABLE_ROWS)
        text(TABLE_X, 326, WHITE, "Rows %u-%u of %u (turn knob)", c->list_top+1,
             c->list_top+TABLE_ROWS, count);
    text(TABLE_X, 344, WHITE, "Unknown/stale %u  Outside %u", waiting, outside);
    text(TABLE_X, 360, GREEN, "<10,000 ft");
    text(TABLE_X+90, 360, CYAN, "10-25,000 ft");
    text(TABLE_X, 374, YELLOW, ">=25,000 ft");
    text(TABLE_X+90, 374, WHITE, "Unknown alt");
    text(TABLE_X, 396, WHITE, "RX %lu  VALID %lu", (unsigned long)c->received, (unsigned long)t->valid_frames);
    text(TABLE_X, 410, WHITE, "DROP %lu", (unsigned long)c->dropped);
    // Use the bottom line to show the network state or an error
    if (c->error) text(12, 460, RED, "%s", c->error);
    else if (!c->network_ready) text(12, 460, YELLOW, "STARTING WIFI...");
    else if (!t->valid_frames) text(12, 460, WHITE, "PicoFlightTracker | 192.168.4.1:5005 | waiting for raw ADS-B");
    else if (now-c->last_packet_ms > 5000) text(12, 460, YELLOW, "NO RECENT DATA | positions expire after %u seconds", ADSB_POSITION_TTL_MS/1000u);
    else text(12, 460, GREEN, "UDP ACTIVE | altitude: barometric");
}

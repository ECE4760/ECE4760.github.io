/*
Offline map background

Projects stored boundary and water paths clips them to the plot and caches the resulting lines
*/

#include "adsb_basemap.h"
#include "adsb_decoder.h"
#include "map_assets/basemap_data.h"
#include "vga16_graphics_v3.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define EARTH_RADIUS_MI 3958.76

// Cache clipped screen endpoints so regular redraws can reuse the same map geometry
typedef struct { int16_t x0, y0, x1, y1; } screen_segment_t;
_Static_assert(sizeof(screen_segment_t) == 8, "Map cache must use eight bytes per segment");
static screen_segment_t segments[ADSB_BASEMAP_MAX_SEGMENTS];
static unsigned segment_count, state_count;
static bool cached, available;
static double cached_lat, cached_lon, cached_range;

// Convert stored offsets around Ithaca into pixels for the current receiver view
static void project(const basemap_point_t *point, double latitude, double longitude,
                    double scale, double *x, double *y) {
    double east = (double)point->x/BASEMAP_UNITS_PER_MI;
    double north = (double)point->y/BASEMAP_UNITS_PER_MI;
    if (latitude != BASEMAP_ORIGIN_LAT || longitude != BASEMAP_ORIGIN_LON) {
        // Recover geographic coordinates before projecting around a receiver outside Ithaca
        double distance = hypot(east, north), arc = distance/EARTH_RADIUS_MI;
        double lat = BASEMAP_ORIGIN_LAT*PI/180, lon = BASEMAP_ORIGIN_LON*PI/180;
        double bearing = atan2(east, north);
        double sin_lat = sin(lat)*cos(arc)+cos(lat)*sin(arc)*cos(bearing);
        sin_lat = fmax(-1, fmin(1, sin_lat));
        double target_lat = asin(sin_lat);
        double target_lon = lon+atan2(sin(bearing)*sin(arc)*cos(lat),
                                      cos(arc)-sin(lat)*sin(target_lat));
        adsb_relative_t relative = adsb_relative(latitude, longitude, target_lat*180/PI, target_lon*180/PI);
        east = relative.east_mi;
        north = relative.north_mi;
    }
    // Screen coordinates increase downward so subtract the north offset
    *x = ADSB_PLOT_CENTER_X+east*scale;
    *y = ADSB_PLOT_CENTER_Y-north*scale;
}

// Clip a line to the circular plot and return false if the cache cannot hold it
static bool add_segment(double x0, double y0, double x1, double y1) {
    double dx = x1-x0, dy = y1-y0;
    double x = x0-ADSB_PLOT_CENTER_X, y = y0-ADSB_PLOT_CENTER_Y;
    double a = dx*dx+dy*dy;
    if (!isfinite(a) || a < 1e-12) return true;
    double b = 2*(x*dx+y*dy), c = x*x+y*y-ADSB_PLOT_RADIUS*ADSB_PLOT_RADIUS;
    // Find the part of the segment between the two intersections with the circle
    double discriminant = b*b-4*a*c;
    if (!isfinite(discriminant) || discriminant < 0) return true;
    double root = sqrt(discriminant);
    double start = fmax(0, (-b-root)/(2*a)), end = fmin(1, (-b+root)/(2*a));
    if (end <= start) return true;
    screen_segment_t line = {(int16_t)lround(x0+start*dx), (int16_t)lround(y0+start*dy),
                             (int16_t)lround(x0+end*dx), (int16_t)lround(y0+end*dy)};
    // Skip a clipped line that rounds to a single pixel
    if (line.x0 == line.x1 && line.y0 == line.y1) return true;
    if (segment_count == ADSB_BASEMAP_MAX_SEGMENTS) return false;
    segments[segment_count++] = line;
    return true;
}

// Rebuild the segment cache only after the receiver location or plot range changes
static bool prepare(double latitude, double longitude, double range) {
    if (cached && cached_lat == latitude && cached_lon == longitude && cached_range == range)
        return available;
    // Remember unavailable views too so repeated redraws do not rebuild them
    cached = true;
    available = false;
    cached_lat = latitude; cached_lon = longitude; cached_range = range;
    segment_count = state_count = 0;
    if (!isfinite(latitude) || !isfinite(longitude) || !isfinite(range) ||
        fabs(latitude) > 90 || fabs(longitude) > 180 || range < 1 || range > BASEMAP_HALF_WIDTH_MI) return false;
    adsb_relative_t center = adsb_relative(BASEMAP_ORIGIN_LAT, BASEMAP_ORIGIN_LON, latitude, longitude);
    // Account for projection stretch away from Ithaca and require the view to fit inside the stored map
    if (center.distance_mi > 1e-8) {
        double arc = (center.distance_mi+range)/EARTH_RADIUS_MI;
        if (arc >= PI) return false;
        double extent = range*arc/sin(arc);
        if (fabs(center.east_mi)+extent > BASEMAP_HALF_WIDTH_MI ||
            fabs(center.north_mi)+extent > BASEMAP_HALF_WIDTH_MI) return false;
    }
    // Start with the coarsest map tolerance that is at most half a screen pixel
    unsigned first = 0;
    while (first+1 < BASEMAP_LOD_COUNT && basemap_lods[first+1].tolerance <= range/ADSB_PLOT_RADIUS/2)
        ++first;
    // Try successively coarser maps until all visible segments fit the cache
    for (unsigned level = first; level < BASEMAP_LOD_COUNT; ++level) {
        segment_count = state_count = 0;
        bool fits = true;
        const basemap_lod_t *lod = &basemap_lods[level];
        double scale = ADSB_PLOT_RADIUS/range;
        bool at_origin = latitude == BASEMAP_ORIGIN_LAT && longitude == BASEMAP_ORIGIN_LON;
        for (unsigned i = 0; i < lod->count; ++i) {
            const basemap_path_t *path = &lod->paths[i];
            double min_x = (double)path->min_x/BASEMAP_UNITS_PER_MI;
            double max_x = (double)path->max_x/BASEMAP_UNITS_PER_MI;
            double min_y = (double)path->min_y/BASEMAP_UNITS_PER_MI;
            double max_y = (double)path->max_y/BASEMAP_UNITS_PER_MI;
            if (at_origin && (min_x > range || max_x < -range || min_y > range || max_y < -range)) continue;
            // Skip water features smaller than one pixel but retain long thin lakes
            if (path->layer && fmax(max_x-min_x, max_y-min_y)*scale < 1) continue;
            const basemap_point_t *points = lod->points+path->offset;
            double x0, y0;
            project(points, latitude, longitude, scale, &x0, &y0);
            for (unsigned j = 1; j < path->count; ++j) {
                double x1, y1;
                project(points+j, latitude, longitude, scale, &x1, &y1);
                if (!add_segment(x0, y0, x1, y1)) { fits = false; break; }
                x0 = x1; y0 = y1;
            }
            if (!fits) break;
            // State boundaries come before the water paths so remember where the color changes
            if (!path->layer) state_count = segment_count;
        }
        if (fits) { available = true; return true; }
    }
    segment_count = state_count = 0;
    return false;
}

// Step through each cached line and keep rounded pixels inside the radar circle
static void draw_segment(screen_segment_t line, int color) {
    int x = line.x0, y = line.y0;
    int dx = abs(line.x1-x), dy = -abs(line.y1-y);
    int sx = x < line.x1 ? 1 : -1, sy = y < line.y1 ? 1 : -1;
    int error = dx+dy;
    for (;;) {
        int rx = x-ADSB_PLOT_CENTER_X, ry = y-ADSB_PLOT_CENTER_Y;
        if (rx*rx+ry*ry <= ADSB_PLOT_RADIUS*ADSB_PLOT_RADIUS)
            drawPixel((short)x, (short)y, (char)color);
        if (x == line.x1 && y == line.y1) break;
        int twice = 2*error;
        if (twice >= dy) { error += dy; x += sx; }
        if (twice <= dx) { error += dx; y += sy; }
    }
}

// Tell the caller if the map is unavailable so it can show the normal radar rings
bool adsb_basemap_draw(double latitude, double longitude, double range) {
    if (!prepare(latitude, longitude, range)) return false;
    for (unsigned i = 0; i < segment_count; ++i)
        draw_segment(segments[i], i < state_count ? MED_GREEN : DARK_BLUE);
    return true;
}

unsigned adsb_basemap_segment_count(void) { return available ? segment_count : 0; }

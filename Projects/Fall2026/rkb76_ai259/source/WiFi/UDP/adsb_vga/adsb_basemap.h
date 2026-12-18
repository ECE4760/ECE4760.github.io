#ifndef ADSB_BASEMAP_H
#define ADSB_BASEMAP_H
#include <stdbool.h>

#define ADSB_PLOT_CENTER_X 214
#define ADSB_PLOT_CENTER_Y 250
#define ADSB_PLOT_RADIUS 192
#define ADSB_BASEMAP_MAX_SEGMENTS 2048u

/* Draw offline geography into the existing back buffer. Returns false without
 * drawing if the full view cannot be covered or the segment budget is exceeded.
 * Projected segments are cached until the receiver location/range changes. */
bool adsb_basemap_draw(double latitude, double longitude, double range_mi);
unsigned adsb_basemap_segment_count(void);

#endif

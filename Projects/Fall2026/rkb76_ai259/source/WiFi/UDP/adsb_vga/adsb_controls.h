#ifndef ADSB_CONTROLS_H
#define ADSB_CONTROLS_H

#include "adsb_decoder.h"

#define ADSB_BUTTON_DEBOUNCE_MS 20u
#define ADSB_BUTTON_HOLD_MS 1000u

typedef enum {
    ADSB_BUTTON_NONE, ADSB_BUTTON_CLICK, ADSB_BUTTON_HOLD
} adsb_button_event_t;

typedef struct {
    bool raw, stable, hold_sent;
    uint64_t changed_ms, pressed_ms;
} adsb_button_t;

typedef enum {
    ADSB_SETTING_NONE = -1,
    ADSB_SETTING_RANGE,
    ADSB_SETTING_VOLUME,
    ADSB_SETTING_ANNOUNCEMENTS,
    ADSB_SETTING_TRAJECTORIES,
    ADSB_SETTING_DISPLAY_MODE,
    ADSB_SETTING_BACK
} adsb_setting_t;

typedef struct {
    bool open, editing;
    adsb_setting_t row;
    double pending_value;
    unsigned volume;
    bool announcements_enabled;
    bool trajectories_enabled;
    bool map_mode;
} adsb_controls_t;

typedef struct {
    bool initialized;
    uint32_t filtered_q8;
    unsigned last_percent;
} adsb_volume_slider_t;

struct adsb_map_config;

/* Pass true while physically pressed. Clicks fire on release; holds fire once. */
adsb_button_event_t adsb_button_poll(adsb_button_t *button, bool down, uint64_t now_ms);

/* Call every 20 ms with an averaged 12-bit ADC reading. Filters noise and
 * applies changes of >=2 percentage points (always allowing 0% and 100%).
 * Returns true when the caller should forward ui->volume to the audio player.
 * Stationary sliders leave menu/serial changes alone. Moving the slider
 * cancels a pending menu volume edit so an old draft cannot restore it. */
bool adsb_volume_slider_poll(adsb_volume_slider_t *slider, uint16_t reading,
                             adsb_controls_t *ui);

/* Routes input to aircraft or Settings. Returns the setting applied, if any.
 * Audio values are mirrored from the player by the caller; an applied audio
 * setting must be forwarded to that player. Range is applied directly. */
adsb_setting_t adsb_controls_input(const adsb_tracker_t *tracker,
                                 struct adsb_map_config *config, uint64_t now_ms,
                                 int steps, adsb_button_event_t event);

#endif

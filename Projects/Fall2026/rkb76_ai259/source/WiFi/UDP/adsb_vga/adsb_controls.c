/*
Flight tracker controls

Reads the volume slider and button and uses encoder steps to select aircraft or edit settings
*/

#include "adsb_controls.h"
#include "adsb_map.h"

// Smooth the ADC reading and report a change only after the slider moves enough
bool adsb_volume_slider_poll(adsb_volume_slider_t *slider, uint16_t reading,
                             adsb_controls_t *ui) {
    if (reading > 4095) reading = 4095;
    // Keep eight fractional bits so small changes are retained during filtering
    uint32_t target = (uint32_t)reading*256;
    bool first = !slider->initialized;
    if (first) slider->filtered_q8 = target;
    else {
        int32_t delta = (int32_t)target-(int32_t)slider->filtered_q8;
        slider->filtered_q8 = (uint32_t)((int32_t)slider->filtered_q8+delta/4);
    }
    unsigned filtered = (slider->filtered_q8+128)/256;
    // Use small dead bands at each end so the slider can reliably reach zero and full volume
    unsigned percent = filtered <= 40 ? 0 : filtered >= 4055 ? 100 : (filtered*100+2047)/4095;
    unsigned difference = percent > slider->last_percent ? percent-slider->last_percent : slider->last_percent-percent;
    slider->initialized = true;
    // Ignore small interior changes so a stationary slider does not override menu or serial settings
    if (!first && (difference == 0 || (difference < 2 && percent != 0 && percent != 100))) return false;
    slider->last_percent = percent;
    ui->volume = percent;
    // Moving the physical slider cancels a pending volume edit in the menu
    if (ui->open && ui->editing && ui->row == ADSB_SETTING_VOLUME) ui->editing = false;
    return true;
}

// Debounce the button then emit a click on release or a single event for a hold
adsb_button_event_t adsb_button_poll(adsb_button_t *b, bool down, uint64_t now) {
    if (down != b->raw) {
        b->raw = down;
        b->changed_ms = now;
    }
    if (b->stable != b->raw && now-b->changed_ms >= ADSB_BUTTON_DEBOUNCE_MS) {
        b->stable = b->raw;
        if (b->stable) {
            b->pressed_ms = b->changed_ms;
            b->hold_sent = false;
        } else if (!b->hold_sent) {
            // Count a hold even if the first sample after the threshold is the release
            b->hold_sent = b->changed_ms-b->pressed_ms >= ADSB_BUTTON_HOLD_MS;
            return b->hold_sent ? ADSB_BUTTON_HOLD : ADSB_BUTTON_CLICK;
        }
    }
    if (b->stable && b->raw && !b->hold_sent && now-b->pressed_ms >= ADSB_BUTTON_HOLD_MS) {
        b->hold_sent = true;
        return ADSB_BUTTON_HOLD;
    }
    return ADSB_BUTTON_NONE;
}

// Keep a menu value within the limits for the current setting
static double clamp(double value, double low, double high) {
    return value < low ? low : value > high ? high : value;
}

// Adjust a draft value while the encoder is editing a setting
static void adjust_value(adsb_controls_t *ui, int steps) {
    if (ui->row == ADSB_SETTING_RANGE) {
        static const double presets[] = {10, 25, 50, 100, 200, 500};
        // Six moves are enough to reach either end even from a custom range set over serial
        int moves = steps > 6 ? 6 : steps < -6 ? -6 : steps;
        while (moves > 0) {
            for (unsigned i = 0; i < sizeof(presets)/sizeof(presets[0]); ++i) {
                if (presets[i] > ui->pending_value) {
                    ui->pending_value = presets[i];
                    break;
                }
            }
            --moves;
        }
        while (moves < 0) {
            for (int i = (int)(sizeof(presets)/sizeof(presets[0]))-1; i >= 0; --i) {
                if (presets[i] < ui->pending_value) {
                    ui->pending_value = presets[i];
                    break;
                }
            }
            ++moves;
        }
    } else if (ui->row == ADSB_SETTING_VOLUME) {
        ui->pending_value = clamp(ui->pending_value+(double)steps*5, 0, 100);
    } else if (ui->row == ADSB_SETTING_ANNOUNCEMENTS || ui->row == ADSB_SETTING_TRAJECTORIES ||
               ui->row == ADSB_SETTING_DISPLAY_MODE) {
        ui->pending_value = clamp(ui->pending_value+steps, 0, 1);
    }
}

adsb_setting_t adsb_controls_input(const adsb_tracker_t *tracker,
                                 adsb_map_config_t *config, uint64_t now,
                                 int steps, adsb_button_event_t event) {
    adsb_controls_t *ui = &config->controls;
    // Use the encoder for aircraft selection until a long press opens settings
    if (!ui->open) {
        if (event == ADSB_BUTTON_HOLD) {
            ui->open = true;
            ui->editing = false;
        } else {
            adsb_map_select(tracker, config, now, steps);
            if (event == ADSB_BUTTON_CLICK && config->selected_icao)
                config->details = !config->details;
        }
        return ADSB_SETTING_NONE;
    }
    if (event == ADSB_BUTTON_HOLD) {
        if (ui->editing) ui->editing = false;
        else ui->open = false;
        return ADSB_SETTING_NONE;
    }
    // Turning the knob changes the draft in edit mode or moves the menu cursor otherwise
    if (ui->editing) adjust_value(ui, steps);
    else ui->row = (adsb_setting_t)clamp((double)ui->row+steps, ADSB_SETTING_RANGE, ADSB_SETTING_BACK);
    if (event != ADSB_BUTTON_CLICK) return ADSB_SETTING_NONE;
    if (ui->editing) {
        // Commit the draft on a click and report the setting so the caller can apply audio changes
        if (ui->row == ADSB_SETTING_RANGE) config->range_mi = ui->pending_value;
        else if (ui->row == ADSB_SETTING_VOLUME) ui->volume = (unsigned)ui->pending_value;
        else if (ui->row == ADSB_SETTING_ANNOUNCEMENTS) ui->announcements_enabled = ui->pending_value != 0;
        else if (ui->row == ADSB_SETTING_TRAJECTORIES) ui->trajectories_enabled = ui->pending_value != 0;
        else if (ui->row == ADSB_SETTING_DISPLAY_MODE) ui->map_mode = ui->pending_value != 0;
        ui->editing = false;
        return ui->row;
    }
    if (ui->row == ADSB_SETTING_BACK) ui->open = false;
    else {
        ui->editing = true;
        // Start an edit from the current value so opening it does not change the setting
        ui->pending_value = ui->row == ADSB_SETTING_RANGE ? config->range_mi :
                            ui->row == ADSB_SETTING_VOLUME ? ui->volume :
                            ui->row == ADSB_SETTING_ANNOUNCEMENTS ? ui->announcements_enabled :
                            ui->row == ADSB_SETTING_TRAJECTORIES ? ui->trajectories_enabled : ui->map_mode;
    }
    return ADSB_SETTING_NONE;
}

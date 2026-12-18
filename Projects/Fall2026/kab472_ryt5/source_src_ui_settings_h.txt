//settings and tuning interfaces support full screens and smaller status-only redraws.
#ifndef SPORTS_SETTINGS_H
#define SPORTS_SETTINGS_H
#include "app/state.h"

void draw_settings(const AppState *state);
void draw_settings_selection(const AppState *state);
void draw_bowling_tuning(const AppState *state);
void draw_bowling_tuning_panel(const AppState *state);
void draw_bowling_tuning_capture(const AppState *state,bool status,bool diagnostics);
void draw_bowling_tuning_raw(const AppState *state);
void tuning_adjust(int direction);
bool settings_handle_command(const char *line);
#endif

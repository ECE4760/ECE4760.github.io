//shared application entry points and globals connect menus, game logic, and rendering.
#ifndef SPORTS_APP_H
#define SPORTS_APP_H
#include "state.h"
#include "pico/mutex.h"

extern AppState app;
extern mutex_t app_lock;
extern bool healthy,calibrated;
extern unsigned shot_seed;

void app_command(const char *line);
void app_help(void);
void app_render_loop(void);
bool app_playback_active(void);
#endif

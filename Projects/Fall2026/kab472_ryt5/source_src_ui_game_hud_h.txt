//shared basketball/cup-pong timing, aiming-marker, and status-display interfaces.
#ifndef SPORTS_GAME_HUD_H
#define SPORTS_GAME_HUD_H
#include "app/state.h"
float toss_elapsed(const AppState *state);
bool toss_complete(const AppState *state);
void draw_toss_hud(const AppState *state,bool basketball);
void draw_toss_capture_status(const AppState *state);
void draw_aim_marker(int x,int y);
bool draw_cached_aim_marker(unsigned owner,int x,int y,bool fresh);
#endif

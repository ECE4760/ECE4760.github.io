//menu drawing and command interfaces used by the application renderer and input handling.
#ifndef SPORTS_MENU_H
#define SPORTS_MENU_H
#include "app/state.h"

void draw_menu(const AppState *state);
void draw_menu_selection(const AppState *state,unsigned old);
void draw_player_setup_selection(const AppState *state,unsigned old);
void draw_quit(const AppState *state);
bool menu_handle_command(const char *line);
void draw_player_setup(const AppState *state);
void draw_multiplayer_results(const AppState *state);
#endif

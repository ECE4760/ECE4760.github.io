//shared multiplayer header interface for the sport views.
#ifndef SPORTS_UI_PLAYERS_H
#define SPORTS_UI_PLAYERS_H
#include "app/state.h"
char ui_player_color(unsigned player);
bool ui_player_header(const AppState *state,const MultiplayerGame *players,const char *game_name);
#endif

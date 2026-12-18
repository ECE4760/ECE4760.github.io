//game lifecycle interface used by menus, input handling, and wireless throw completion.
#ifndef SPORTS_GAME_SESSION_H
#define SPORTS_GAME_SESSION_H
#include "app/state.h"
bool game_view(AppView view);
bool toss_view(AppView view);
bool game_over(const AppState *state);
float game_duration(const AppState *state);
void game_enter(AppView view);
void game_reset(void);
//dispatch to the selected sport, save the score, and mark when its player turn should end.
void game_finish_throw(void);
void game_choose_players(AppView view);
//initialize up to five separate player records, or resume a match with the same player count.
void game_start_players(unsigned count);
//wait for animation completion, skip finished players, and show results when everyone is done.
void game_update_turn(void);
//copy the active score/rack into that player bank before changing screens or turns.
void game_store_player(void);
const MultiplayerGame *game_players(const AppState *state);
#endif

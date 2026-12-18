//cup-pong rendering interface separates the game scene from surrounding status information.
#ifndef SPORTS_CUP_PONG_VIEW_H
#define SPORTS_CUP_PONG_VIEW_H
#include <stdbool.h>
struct AppState;
void draw_cup_pong_view(void);
//choose between a full scene draw and cached ball updates, then draw the game status when requested.
void draw_cup_pong_game(const struct AppState *state,bool scene_only);
#endif

//drawing interface for the bowling scene and its score/status display.
#ifndef SPORTS_BOWLING_VIEW_H
#define SPORTS_BOWLING_VIEW_H
#include "app/state.h"
void draw_bowling(const AppState *state);
void draw_bowling_capture(const AppState *state,bool status,bool diagnostics);
//composite changed sprites without clearing the alley, during aiming/playback.
void draw_bowling_animation(const AppState *state);
const char *bowling_path_result(const BowlPath *path);
char bowling_roll_mark(const BowlGame *game,int frame,int ball);
#endif

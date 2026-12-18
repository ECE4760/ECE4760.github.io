//basketball rendering accepts application state; scene-only updates avoid repainting the full interface.
#ifndef SPORTS_BASKETBALL_VIEW_H
#define SPORTS_BASKETBALL_VIEW_H
#include <stdbool.h>
struct AppState;
void draw_basketball_view(void);
//update the ball against the cached scene and include the shared toss hud on full interface draws.
void draw_basketball_game(const struct AppState *state,bool scene_only);
#endif

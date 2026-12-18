//screen-space sprite descriptions and cache operations used by bowling rendering.
#ifndef SPORTS_BOWLING_ANIMATION_H
#define SPORTS_BOWLING_ANIMATION_H
#include "app/state.h"
typedef struct { int x,y,r; } BowlBallSprite;
typedef struct { int x,y; bool visible,down; } BowlPinSprite;
int bowling_project_x(float x,float y);
int bowling_project_y(float y);
//capture the pin-deck background before animated pins and ball are composited over it.
void bowling_cache_deck(void);
//save the pixels beneath the initial ball so its old position can later be restored.
void bowling_cache_ball(const BowlBallSprite *ball,const BowlPinSprite pins[10],unsigned last,unsigned standing);
//update the ball, pin deck, and trail patches; request a full redraw when the cache is unsuitable.
bool bowling_update_sprites(const AppState *state,const BowlBallSprite *ball,
                           const BowlPinSprite pins[10],unsigned last,unsigned standing,
                           void (*overview)(unsigned));
#endif

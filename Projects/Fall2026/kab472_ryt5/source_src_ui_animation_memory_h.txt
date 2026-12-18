//shared scratch buffers reduce ram use; ownership changes invalidate the previous view cache.
#ifndef SPORTS_ANIMATION_MEMORY_H
#define SPORTS_ANIMATION_MEMORY_H
#include <stdbool.h>
enum { ANIMATION_BOWLING=1,ANIMATION_BASKETBALL,ANIMATION_CUP_PONG };
enum { ANIMATION_DECK_W=160,ANIMATION_DECK_H=44,ANIMATION_BALL_BYTES=2304,SPRITE_PIXELS=2048 };
//only one game is visible. Reuse bowling's patches for the other games.
typedef union {
    struct { unsigned char deck[ANIMATION_DECK_W*ANIMATION_DECK_H/2],under[2][ANIMATION_BALL_BYTES]; } bowling;
    struct { unsigned char under[2][SPRITE_PIXELS/2],colors[SPRITE_PIXELS/2],coverage[SPRITE_PIXELS/8]; } sprite;
} AnimationMemory;
extern AnimationMemory animation_memory;
bool animation_claim(unsigned owner);
bool animation_owned_by(unsigned owner);
#endif

//sprite canvas operations build a moving object and mask portions hidden behind scene geometry.
#ifndef SPORTS_UI_SPRITE_H
#define SPORTS_UI_SPRITE_H
#include "animation_memory.h"
//these raster operations build a small transparent sprite, never the VGA buffer.
//select scratch-buffer ownership and define the clipped rectangle for the next sprite.
void ui_sprite_begin(unsigned owner,int x,int y,int w,int h);
void ui_sprite_occluding(bool occluding);
bool ui_sprite_intersects(int x,int y,int w,int h);
//write a sprite pixel or mask it out when foreground geometry should hide the moving object.
void ui_sprite_pixel(int x,int y,char color);
void ui_sprite_hline(int x,int y,int w,char color);
void ui_sprite_line(int x0,int y0,int x1,int y1,char color);
void ui_sprite_rect(int x,int y,int w,int h,char color,bool filled);
void ui_sprite_ellipse(int x,int y,int rx,int ry,char color);
void ui_sprite_circle(int x,int y,int radius,char color,bool filled);
//fresh=true captures a newly painted static scene. Otherwise restore/composite
//only changed ball pixels, retaining the scenery and its foreground occlusion.
bool ui_sprite_present(bool fresh);
#endif

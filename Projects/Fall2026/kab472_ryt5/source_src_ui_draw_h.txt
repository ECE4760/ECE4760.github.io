//shared drawing helpers apply display aspect correction and standard text/button styling.
#ifndef SPORTS_UI_DRAW_H
#define SPORTS_UI_DRAW_H
#include <stdbool.h>
#include "drivers/vga/vga16_graphics_v3.h"
#define DISPLAY_X_CORRECTION 0.75f
#define BOTTOM_SAFE_MARGIN 8
void ui_label(int x,int y,char color,const char *text);
void ui_title(int x,int y,char color,const char *text);
void ui_header(const char *name);
void ui_fill_circle(int x,int y,int radius,char color);
void ui_circle(int x,int y,int radius,char color);
void ui_ellipse(int x,int y,int rx,int ry,char color);
void ui_button(int x,int y,int w,int h,const char *name,const char *detail,bool selected);
void ui_button_highlight(int x,int y,int w,int h,bool selected);
#endif

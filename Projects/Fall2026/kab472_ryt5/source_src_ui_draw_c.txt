//common text, shapes, and button drawing keep the screens visually consistent.
#include "draw.h"
#include <math.h>

void ui_label(int x,int y,char color,const char *s){
    drawTextGLCD(x,y,(char *)s,color,WHITE);
}
void ui_title(int x,int y,char color,const char *s){
    drawTextArial24(x,y,(char *)s,color,WHITE);
}
void ui_header(const char *name){
    ui_title(24,10,BLUE,name);
    ui_label(418,14,BLUE,"MENU / SETTINGS / QUIT");
    ui_label(418,28,BLACK,"RED / Enter: game menu");
    drawHLine(24,46,592,LIGHT_BLUE);
}
void ui_fill_circle(int x,int y,int radius,char color){
    int rx=(int)lroundf(radius*DISPLAY_X_CORRECTION);
    if(rx<1)rx=1;
    for(int dy=-radius;dy<=radius;dy++){
        float n=(float)(dy*dy)/(float)(radius*radius);
        int dx=(int)lroundf(rx*sqrtf(fmaxf(0,1-n)));
        drawHLine(x-dx,y+dy,2*dx+1,color);
    }
}
void ui_circle(int x,int y,int radius,char color){
    int rx=(int)lroundf(radius*DISPLAY_X_CORRECTION);
    if(rx<1)rx=1;
    for(int dy=-radius;dy<=radius;dy++){
        float n=(float)(dy*dy)/(float)(radius*radius);
        int dx=(int)lroundf(rx*sqrtf(fmaxf(0,1-n)));
        drawPixel(x-dx,y+dy,color);drawPixel(x+dx,y+dy,color);
    }
    for(int dx=-rx;dx<=rx;dx++){
        float n=(float)(dx*dx)/(float)(rx*rx);
        int dy=(int)lroundf(radius*sqrtf(fmaxf(0,1-n)));
        drawPixel(x+dx,y-dy,color);drawPixel(x+dx,y+dy,color);
    }
}
void ui_ellipse(int x,int y,int rx,int ry,char color){
    for(int dy=-ry;dy<=ry;dy++){
        float n=(float)(dy*dy)/(float)(ry*ry);
        int dx=(int)lroundf(rx*sqrtf(fmaxf(0,1-n)));
        drawPixel(x-dx,y+dy,color);drawPixel(x+dx,y+dy,color);
    }
    //sampling both axes keeps wide, shallow ellipses continuous at the rim.
    for(int dx=-rx;dx<=rx;dx++){
        float n=(float)(dx*dx)/(float)(rx*rx);
        int dy=(int)lroundf(ry*sqrtf(fmaxf(0,1-n)));
        drawPixel(x+dx,y-dy,color);drawPixel(x+dx,y+dy,color);
    }
}

void ui_button_highlight(int x,int y,int w,int h,bool selected){
    drawRect(x,y,w,h,selected?BLUE:LIGHT_BLUE);
    drawRect(x+2,y+2,w-4,h-4,selected?BLUE:WHITE);
}
void ui_button(int x,int y,int w,int h,const char *name,const char *detail,bool selected){
    fillRect(x,y,w,h,WHITE);ui_button_highlight(x,y,w,h,selected);
    ui_label(x+12,y+14,BLUE,name);ui_label(x+12,y+h-22,BLACK,detail);
}

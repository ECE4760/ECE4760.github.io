//composite small moving sprites against saved background pixels to avoid full-screen redraws.
#include "sprite.h"
#include "draw.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
typedef struct { int x,y,w,h; } Rect;
static Rect current,previous;
static unsigned owner,under_index;
static bool valid,canvas_ok,occluding;
#define buffers animation_memory.sprite
static unsigned get(const unsigned char *p,int i){return (p[i/2]>>((i&1)*4))&15u;}
static void put(unsigned char *p,int i,unsigned c){unsigned s=(i&1)*4;p[i/2]=(p[i/2]&~(15u<<s))|(c<<s);}
static bool inside(Rect r,int x,int y){return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;}
static unsigned pixel(int x,int y){return (unsigned)readPixel(x,y)&15u;}
//select scratch-buffer ownership and define the clipped rectangle for the next sprite.
void ui_sprite_begin(unsigned next_owner,int x,int y,int w,int h){
    if(animation_claim(next_owner))valid=false;
    owner=next_owner;current=(Rect){x,y,w,h};occluding=false;
    canvas_ok=w>=0&&h>=0&&w*h<=SPRITE_PIXELS&&x>=0&&y>=0&&x+w<=640&&y+h<=480;
    memset(buffers.coverage,0,sizeof(buffers.coverage));
}
void ui_sprite_occluding(bool value){occluding=value;}
bool ui_sprite_intersects(int x,int y,int w,int h){
    return canvas_ok&&current.w&&current.h&&x<current.x+current.w&&x+w>current.x&&y<current.y+current.h&&y+h>current.y;
}
//write a sprite pixel or mask it out when foreground geometry should hide the moving object.
void ui_sprite_pixel(int x,int y,char color){
    if(!canvas_ok||!inside(current,x,y))return;
    int i=(y-current.y)*current.w+x-current.x;unsigned bit=1u<<(i&7);
    if(occluding)buffers.coverage[i/8]&=~bit;
    else{buffers.coverage[i/8]|=bit;put(buffers.colors,i,(unsigned)color&15u);}
}
void ui_sprite_hline(int x,int y,int w,char color){
    int end=x+w;if(x<current.x)x=current.x;if(end>current.x+current.w)end=current.x+current.w;
    if(y<current.y||y>=current.y+current.h)return;
    for(;x<end;x++)ui_sprite_pixel(x,y,color);
}
void ui_sprite_line(int x0,int y0,int x1,int y1,char color){
    bool steep=abs(y1-y0)>abs(x1-x0);
    if(steep){int t=x0;x0=y0;y0=t;t=x1;x1=y1;y1=t;}
    if(x0>x1){int t=x0;x0=x1;x1=t;t=y0;y0=y1;y1=t;}
    int dx=x1-x0,dy=abs(y1-y0),err=dx/2,step=y0<y1?1:-1;
    for(;x0<=x1;x0++){
        if(steep)ui_sprite_pixel(y0,x0,color);else ui_sprite_pixel(x0,y0,color);
        err-=dy;if(err<0){y0+=step;err+=dx;}
    }
}
void ui_sprite_rect(int x,int y,int w,int h,char color,bool filled){
    if(!ui_sprite_intersects(x,y,w,h))return;
    if(filled){for(int row=y;row<y+h;row++)ui_sprite_hline(x,row,w,color);}
    else{
        ui_sprite_hline(x,y,w,color);ui_sprite_hline(x,y+h-1,w,color);
        for(int row=y;row<y+h;row++){ui_sprite_pixel(x,row,color);ui_sprite_pixel(x+w-1,row,color);}
    }
}
void ui_sprite_ellipse(int x,int y,int rx,int ry,char color){
    if(rx<1||ry<1)return;
    for(int dy=-ry;dy<=ry;dy++){
        int dx=(int)lroundf(rx*sqrtf(fmaxf(0,1-(float)(dy*dy)/(ry*ry))));
        ui_sprite_pixel(x-dx,y+dy,color);ui_sprite_pixel(x+dx,y+dy,color);
    }
    for(int dx=-rx;dx<=rx;dx++){
        int dy=(int)lroundf(ry*sqrtf(fmaxf(0,1-(float)(dx*dx)/(rx*rx))));
        ui_sprite_pixel(x+dx,y-dy,color);ui_sprite_pixel(x+dx,y+dy,color);
    }
}
void ui_sprite_circle(int x,int y,int r,char color,bool filled){
    if(r<1)return;
    int rx=(int)lroundf(r*DISPLAY_X_CORRECTION);if(rx<1)rx=1;
    if(!filled){ui_sprite_ellipse(x,y,rx,r,color);return;}
    for(int dy=-r;dy<=r;dy++){
        int dx=(int)lroundf(rx*sqrtf(fmaxf(0,1-(float)(dy*dy)/(r*r))));
        ui_sprite_hline(x-dx,y+dy,2*dx+1,color);
    }
}
static void composite(Rect r,unsigned next){
    for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++){
        bool in_current=inside(current,x,y);
        int i=in_current?(y-current.y)*current.w+x-current.x:(y-previous.y)*previous.w+x-previous.x;
        unsigned color=get(buffers.under[in_current?next:under_index],i);
        if(in_current&&(buffers.coverage[i/8]&(1u<<(i&7))))color=get(buffers.colors,i);
        if(pixel(x,y)!=color)drawPixel(x,y,color);
    }
}
bool ui_sprite_present(bool fresh){
    if(!canvas_ok||!animation_owned_by(owner)||(!fresh&&!valid))return false;
    if(fresh){previous=(Rect){0};under_index=0;}
    unsigned next=under_index^1u;
    for(int y=0;y<current.h;y++)for(int x=0;x<current.w;x++){
        int px=current.x+x,py=current.y+y;
        unsigned color=inside(previous,px,py)?get(buffers.under[under_index],(py-previous.y)*previous.w+px-previous.x):pixel(px,py);
        put(buffers.under[next],y*current.w+x,color);
    }
    composite(previous,next);composite(current,next);
    previous=current;under_index=next;valid=true;return true;
}

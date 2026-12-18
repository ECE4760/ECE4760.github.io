//cache background patches and composite moving balls/pins without clearing the whole display.
#include "animation.h"
#include "ui/draw.h"
#include "ui/animation_memory.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

//all visible pin silhouettes fit here, including the bounded sliding pins.
//save only this patch and the ball's background, rather than a second frame.
enum { DECK_X=240,DECK_Y=124,DECK_W=ANIMATION_DECK_W,DECK_H=ANIMATION_DECK_H,BALL_BYTES=ANIMATION_BALL_BYTES };
typedef struct { int x,y,w,h; } Rect;
#define deck animation_memory.bowling.deck
#define under animation_memory.bowling.under
static BowlPinSprite previous_pins[10];
static Rect previous_ball;
static unsigned previous_last,previous_standing,under_index;
static bool valid,trail_changed_deck;

static unsigned pixel(int x,int y){return (unsigned)readPixel(x,y)&15u;}
static unsigned unpack(const unsigned char *data,int i){return (data[i/2]>>((i&1)*4))&15u;}
static void pack(unsigned char *data,int i,unsigned color){
    unsigned shift=(i&1)*4;data[i/2]=(data[i/2]&~(15u<<shift))|(color<<shift);
}
static bool contains(Rect r,int x,int y){return x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h;}
static bool on_deck(int x,int y){return contains((Rect){DECK_X,DECK_Y,DECK_W,DECK_H},x,y);}
static bool touches_deck(Rect r){return r.x<DECK_X+DECK_W&&r.x+r.w>DECK_X&&r.y<DECK_Y+DECK_H&&r.y+r.h>DECK_Y;}
static Rect ball_rect(const BowlBallSprite *b){
    int rx=(int)lroundf(b->r*DISPLAY_X_CORRECTION);return (Rect){b->x-rx,b->y-b->r,2*rx+1,2*b->r+1};
}
static void span(unsigned char *row,int left,int width,int from,int to,unsigned color){
    if(from<left)from=left;if(to>=left+width)to=left+width-1;
    if(from<=to)memset(row+from-left,color,(size_t)(to-from+1));
}
static void circle_row(unsigned char *row,int left,int width,int y,int cx,int cy,int r,unsigned color){
    int dy=y-cy;if(dy < -r||dy>r)return;
    int rx=(int)lroundf(r*DISPLAY_X_CORRECTION);if(rx<1)rx=1;
    int dx=r?(int)lroundf(rx*sqrtf(fmaxf(0,1-(float)(dy*dy)/(r*r)))):0;
    span(row,left,width,cx-dx,cx+dx,color);
}
static void ball_row(unsigned char *row,int left,int width,int y,const BowlBallSprite *b){
    circle_row(row,left,width,y,b->x,b->y,b->r,BLUE);
    int hx=b->x-(int)lroundf(b->r*DISPLAY_X_CORRECTION/3);
    circle_row(row,left,width,y,hx,b->y-b->r/3,b->r/5,CYAN);
}
static void pin_row(unsigned char *row,int y,const BowlPinSprite *p){
    if(!p->visible||y<p->y-14||y>p->y+1)return;
    if(p->down){
        if(y>=p->y-4&&y<p->y-1)span(row,DECK_X,DECK_W,p->x-5,p->x+4,RED);
        circle_row(row,DECK_X,DECK_W,y,p->x-5,p->y-2,2,RED);
        circle_row(row,DECK_X,DECK_W,y,p->x+5,p->y-2,2,RED);
    }else{
        circle_row(row,DECK_X,DECK_W,y,p->x,p->y-2,3,WHITE);
        circle_row(row,DECK_X,DECK_W,y,p->x,p->y-5,3,WHITE);
        if(y>=p->y-10&&y<p->y-4)span(row,DECK_X,DECK_W,p->x-1,p->x+1,WHITE);
        circle_row(row,DECK_X,DECK_W,y,p->x,p->y-12,2,WHITE);
        if(y==p->y-9)span(row,DECK_X,DECK_W,p->x-1,p->x+1,RED);
    }
}
static void update_deck(const BowlBallSprite *ball,const BowlPinSprite pins[10]){
    unsigned char row[DECK_W];
    for(int y=DECK_Y;y<DECK_Y+DECK_H;y++){
        for(int x=0;x<DECK_W;x++)row[x]=unpack(deck,(y-DECK_Y)*DECK_W+x);
        for(int i=9;i>=0;i--)pin_row(row,y,&pins[i]);
        ball_row(row,DECK_X,DECK_W,y,ball);
        //never erase a pin/ball first: write only its final composited pixels.
        for(int x=0;x<DECK_W;x++)if(pixel(DECK_X+x,y)!=row[x])drawPixel(DECK_X+x,y,row[x]);
    }
}
static void trail_pixel(int x,int y){
    if(on_deck(x,y)){
        pack(deck,(y-DECK_Y)*DECK_W+x-DECK_X,YELLOW);trail_changed_deck=true;
    }else if(contains(previous_ball,x,y)){
        pack(under[under_index],(y-previous_ball.y)*previous_ball.w+x-previous_ball.x,YELLOW);
    }else drawPixel(x,y,YELLOW);
}
static void trail_line(int x0,int y0,int x1,int y1){
    //match the VGA driver's drawLine rasterization, including tie-breaking.
    bool steep=abs(y1-y0)>abs(x1-x0);
    if(steep){int t=x0;x0=y0;y0=t;t=x1;x1=y1;y1=t;}
    if(x0>x1){int t=x0;x0=x1;x1=t;t=y0;y0=y1;y1=t;}
    int dx=x1-x0,dy=abs(y1-y0),err=dx/2,step=y0<y1?1:-1;
    for(;x0<=x1;x0++){
        if(steep)trail_pixel(y0,x0);else trail_pixel(x0,y0);
        err-=dy;if(err<0){y0+=step;err+=dx;}
    }
}
static void update_ball_rect(Rect r,Rect next,const BowlBallSprite *ball,unsigned next_index){
    unsigned char row[64];
    for(int y=r.y;y<r.y+r.h;y++){
        for(int x=r.x;x<r.x+r.w;x++){
            bool in_next=contains(next,x,y);
            row[x-r.x]=in_next?unpack(under[next_index],(y-next.y)*next.w+x-next.x):
                unpack(under[under_index],(y-previous_ball.y)*previous_ball.w+x-previous_ball.x);
        }
        ball_row(row,r.x,r.w,y,ball);
        for(int x=r.x;x<r.x+r.w;x++)if(!on_deck(x,y)&&pixel(x,y)!=row[x-r.x])drawPixel(x,y,row[x-r.x]);
    }
}
//capture the pin-deck background before animated pins and ball are composited over it.
void bowling_cache_deck(void){
    animation_claim(ANIMATION_BOWLING);
    valid=false;
    for(int y=0;y<DECK_H;y++)for(int x=0;x<DECK_W;x++)pack(deck,y*DECK_W+x,pixel(DECK_X+x,DECK_Y+y));
}
//save the pixels beneath the initial ball so its old position can later be restored.
void bowling_cache_ball(const BowlBallSprite *ball,const BowlPinSprite pins[10],unsigned last,unsigned standing){
    previous_ball=ball_rect(ball);under_index=0;
    if(previous_ball.w*previous_ball.h>2*BALL_BYTES)return;
    for(int y=0;y<previous_ball.h;y++)for(int x=0;x<previous_ball.w;x++)
        pack(under[0],y*previous_ball.w+x,pixel(previous_ball.x+x,previous_ball.y+y));
    memcpy(previous_pins,pins,sizeof(previous_pins));previous_last=last;previous_standing=standing;valid=true;
}
//update the ball, pin deck, and trail patches; request a full redraw when the cache is unsuitable.
bool bowling_update_sprites(const AppState *d,const BowlBallSprite *ball,const BowlPinSprite pins[10],
                           unsigned last,unsigned standing,void (*overview)(unsigned)){
    Rect next=ball_rect(ball);
    if(!animation_owned_by(ANIMATION_BOWLING)||!valid||last<previous_last||next.w>64||next.w*next.h>2*BALL_BYTES)return false;
    trail_changed_deck=false;
    for(unsigned i=previous_last+1;i<=last;i++){
        const BowlPoint *a=&d->path.points[i-1],*b=&d->path.points[i];
        trail_line(bowling_project_x(a->x,a->y),bowling_project_y(a->y),
                   bowling_project_x(b->x,b->y),bowling_project_y(b->y));
    }
    unsigned next_index=under_index^1u;
    for(int y=0;y<next.h;y++)for(int x=0;x<next.w;x++){
        int px=next.x+x,py=next.y+y;
        unsigned color=contains(previous_ball,px,py)?
            unpack(under[under_index],(py-previous_ball.y)*previous_ball.w+px-previous_ball.x):pixel(px,py);
        pack(under[next_index],y*next.w+x,color);
    }
    if(trail_changed_deck||touches_deck(previous_ball)||touches_deck(next)||memcmp(previous_pins,pins,sizeof(previous_pins)))
        update_deck(ball,pins);
    update_ball_rect(previous_ball,next,ball,next_index);
    update_ball_rect(next,next,ball,next_index);
    if(standing!=previous_standing)overview(standing);
    previous_ball=next;under_index=next_index;previous_last=last;previous_standing=standing;
    memcpy(previous_pins,pins,sizeof(previous_pins));return true;
}

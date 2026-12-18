//project the bowling lane and pin animation into the player-facing perspective view.
#include "view.h"
#include "animation.h"
#include "ui/draw.h"
#include "ui/players.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <math.h>

#define CAMERA_CENTER_X 320
#define CAMERA_X_SCALE 190.0f
#define CAMERA_Y_SCALE 90.0f
#define CAMERA_DEPTH 0.30f
#define FOUL_LINE_Y 400
static float perspective(float y){return 1.0f/(1.0f+CAMERA_DEPTH*y);}
int bowling_project_x(float x,float y){return CAMERA_CENTER_X+(int)lroundf(x*CAMERA_X_SCALE*perspective(y));}
int bowling_project_y(float y){return FOUL_LINE_Y-(int)lroundf(y*CAMERA_Y_SCALE*perspective(y));}
char bowling_roll_mark(const BowlGame *g,int f,int b){
    int n=g->rolls[f][b];if(n<0)return ' ';
    if(b==1&&g->rolls[f][0]<10&&g->rolls[f][0]+n==10)return '/';
    if(f==9&&b==2&&g->rolls[f][0]==10&&g->rolls[f][1]<10&&g->rolls[f][1]+n==10)return '/';
    return n==10?'X':n==0?'-':(char)('0'+n);
}
static void draw_scorecard(const BowlGame *g){
    for(int f=0;f<10;f++){
        int x=20+f*60;char text[12];
        bool active=!g->over&&(unsigned)f==g->frame;
        drawRect(x,52,60,44,active?BLUE:LIGHT_BLUE);
        snprintf(text,sizeof(text),"%d",f+1);ui_label(x+3,55,BLUE,text);
        //separate roll slots so e.g. 4 and 3 cannot read as "43".
        for(int b=0;b<(f==9?3:2);b++){
            char mark[2]={bowling_roll_mark(g,f,b),'\0'};
            int roll_x=f==9?x+20+b*16:x+24+b*24;
            ui_label(roll_x,55,BLACK,mark);
        }
        if(g->cumulative[f]>=0)snprintf(text,sizeof(text),"%d",g->cumulative[f]);
        else snprintf(text,sizeof(text),"--");
        ui_label(x+23,79,active?BLUE:BLACK,text);
    }
}
const char *bowling_path_result(const BowlPath *p){
    if(p->knocked==10)return "STRIKE! / 10 PINS DOWN";
    if(p->knocked)return "PINS DOWN / full trajectory shown";
    if(p->pin<0&&p->gutter)return "GUTTER / missed the rack";
    return p->stopped?"BALL STOPPED":"MISSED PINS";
}
static void draw_pin_overview(unsigned standing){
    char text[32];
    fillRect(466,154,144,136,WHITE);
    //use the alley's orange boards, lengthwise seams, white edges and gutters.
    fillRect(466,154,144,112,DARK_BLUE);
    const int left=472,right=603;
    fillRect(left,154,right-left+1,112,ORANGE);
    for(int board=0;board<=16;board++){
        int x=left+board*(right-left)/16;
        drawVLine(x,154,112,DARK_ORANGE);
    }
    drawVLine(left,154,112,WHITE);drawVLine(right,154,112,WHITE);
    drawRect(466,154,144,136,DARK_BLUE);
    for(int i=0;i<BOWL_PIN_COUNT;i++){
        float x,y;bowl_pin(i,&x,&y);
        int px=538+(int)lroundf(x*26/.55f);
        int py=250-(int)lroundf((y-BOWL_HEAD_PIN_Y)*24/.476314f);
        if(standing&(1u<<i)){
            ui_fill_circle(px+2,py+2,10,DARK_ORANGE);
            ui_fill_circle(px,py,10,WHITE);
            ui_fill_circle(px,py,3,RED);
        }else{
            ui_fill_circle(px,py,2,BLACK);
        }
    }
    unsigned up=(unsigned)__builtin_popcount(standing&BOWL_FULL_RACK);
    int length=snprintf(text,sizeof(text),"%u down / %u remaining",BOWL_PIN_COUNT-up,up);
    ui_label(538-length*3,274,BLACK,text);
}
typedef struct {
    unsigned last,standing;
    BowlBallSprite ball;
    BowlPinSprite pins[10];
} BowlVisual;
static BowlVisual bowling_visual(const AppState *d,float elapsed){
    BowlVisual v={0};
    if(d->has_shot)while(v.last+1<d->path.count&&d->path.points[v.last+1].t<=elapsed)v.last++;
    const BowlPinFrame *frame=NULL,*next=NULL;float blend=0;
    if(d->has_shot&&d->path.pin_frames&&elapsed>=d->path.pins[0].t){
        unsigned f=0;while(f+1<d->path.pin_frames&&d->path.pins[f+1].t<=elapsed)f++;
        frame=&d->path.pins[f];
        if(f+1<d->path.pin_frames){next=&d->path.pins[f+1];blend=fminf(1,(elapsed-frame->t)/(next->t-frame->t));}
    }
    unsigned rack=d->has_shot?d->path.standing:d->game.standing;
    v.standing=rack&~(frame?frame->down:0u);
    for(int i=0;i<10;i++){
        if(!(rack&(1u<<i)))continue;
        float x,y;bowl_pin(i,&x,&y);
        if(frame){
            x=frame->x[i];y=frame->y[i];
            if(next){x+=(next->x[i]-x)*blend;y+=(next->y[i]-y)*blend;}
            if(fabsf(x)>2.0f||y>BOWL_LENGTH+.3f||y<BOWL_HEAD_PIN_Y-.7f)continue;
        }
        v.pins[i]=(BowlPinSprite){bowling_project_x(x,y),bowling_project_y(y),true,frame&&(frame->down&(1u<<i))};
    }
    float x=d->has_shot?d->path.points[v.last].x:d->tuning.start_x;
    float y=d->has_shot?d->path.points[v.last].y:0;
    int r=(int)lroundf(BOWL_BALL_RADIUS*CAMERA_X_SCALE*perspective(y));
    v.ball=(BowlBallSprite){bowling_project_x(x,y),bowling_project_y(y)-r,r};
    return v;
}
static void draw_bowling_status(const AppState *d,const BowlGame *shown,bool complete){
    char text[100];
    const char *status="";char color=BLUE;
    switch(d->state){
        case NEED_CAL:status="Controller flat, +Z up. Click RED or type CAL.";break;
        case READY:status="READY: Hold RED to bowl. UP + RED for menu.";break;
        case CALIBRATING:status="KEEP STILL / +Z UP";break;
        case COUNTDOWN:snprintf(text,sizeof(text),"GET READY  %u",d->countdown);status=text;break;
        case RECORDING:status=d->phase==1?"RECORDING / release RED to finish":"HOLD STILL";color=d->phase==1?MED_GREEN:BLUE;break;
        case PLAYING:break;
        case BAD_CAPTURE:status="PLEASE TRY AGAIN";color=RED;break;
        case SENSOR_ERROR:status="CHECK IMU WIRING";color=RED;break;
    }
    if(shown->over)status="GAME OVER: RED/Enter or NEWGAME to play again.";
    else if(d->state==PLAYING)status=complete?"Roll complete. RED/Enter for the next roll.":"BALL IN PLAY / wait for pins to settle";
    ui_label(26,38,color,status);
}
static void draw_bowling_diagnostics(const AppState *d){
    char text[100];
    snprintf(text,sizeof(text),"Samples %u / I2C %u / gaps %u / rail %u",d->samples,d->errors,d->missed,d->rail);
    ui_label(350,446-BOTTOM_SAFE_MARGIN,BLACK,text);
}
void draw_bowling_capture(const AppState *d,bool status,bool diagnostics){
    if(status){fillRect(24,38,592,8,WHITE);draw_bowling_status(d,&d->game,false);}
    if(diagnostics){fillRect(350,438,276,8,WHITE);draw_bowling_diagnostics(d);}
}
static void draw_bowling_frame(const AppState *d,bool scene_only){
    char text[100];
    float elapsed=(float)(time_us_64()-d->animation_start)/1000000.0f;
    BowlVisual visual=bowling_visual(d,elapsed);
    if(scene_only&&bowling_update_sprites(d,&visual.ball,visual.pins,visual.last,visual.standing,draw_pin_overview))return;
    bool complete=d->has_shot&&elapsed>=d->path.duration;
    const BowlGame *shown=d->has_shot&&!complete?&d->before_roll:&d->game;
    clearLowFrame(0,WHITE);
    if(!ui_player_header(d,&d->multiplayer[0],"BOWLING")){
        ui_title(24,10,BLUE,"BOWLING");
        snprintf(text,sizeof(text),"Frame %u / Roll %u",shown->frame+1,shown->ball+1);
        ui_label(200,14,BLUE,shown->over?"GAME COMPLETE":text);
        snprintf(text,sizeof(text),"Score %u",shown->total);ui_label(200,28,BLUE,text);
    }
    draw_scorecard(shown);
    draw_bowling_status(d,shown,complete);
    drawHLine(24,104,592,LIGHT_BLUE);
    ui_label(232,112,BLUE,"APPROACH / FULL LANE");
    //match the sky blue surroundings of the basketball and cup pong scenes.
    //animation leaves the header, scorecard, and footer intact.
    fillRect(16,124,609,306,LIGHT_BLUE);
    //a dark back wall keeps the separated white pin silhouettes visible.
    fillRect(250,124,140,60,DARK_BLUE);
    //visible approach behind the foul line gives a fixed, pulled-back view.
    fillRect(16,FOUL_LINE_Y,609,30,ORANGE);
    //fill trapezoid row by row: boards converge toward the far pin deck.
    for(int row=bowling_project_y(BOWL_LENGTH);row<=FOUL_LINE_Y;row++){
        float distance=FOUL_LINE_Y-row;
        float y=distance/(CAMERA_Y_SCALE-CAMERA_DEPTH*distance);
        int left=bowling_project_x(-BOWL_HALF_WIDTH,y),right=bowling_project_x(BOWL_HALF_WIDTH,y);
        int gutter=(int)(12*perspective(y));
        drawHLine(left-gutter,row,right-left+2*gutter+1,DARK_BLUE);
        drawHLine(left,row,right-left+1,ORANGE);
    }
    for(int board=0;board<=16;board++){
        float x=-BOWL_HALF_WIDTH+board*(2*BOWL_HALF_WIDTH/16);
        drawLine(bowling_project_x(x,0),bowling_project_y(0),bowling_project_x(x,BOWL_LENGTH),bowling_project_y(BOWL_LENGTH),DARK_ORANGE);
    }
    drawLine(bowling_project_x(-BOWL_HALF_WIDTH,0),bowling_project_y(0),bowling_project_x(-BOWL_HALF_WIDTH,BOWL_LENGTH),bowling_project_y(BOWL_LENGTH),WHITE);
    drawLine(bowling_project_x(BOWL_HALF_WIDTH,0),bowling_project_y(0),bowling_project_x(BOWL_HALF_WIDTH,BOWL_LENGTH),bowling_project_y(BOWL_LENGTH),WHITE);
    drawHLine(bowling_project_x(-BOWL_HALF_WIDTH,0),FOUL_LINE_Y,bowling_project_x(BOWL_HALF_WIDTH,0)-bowling_project_x(-BOWL_HALF_WIDTH,0)+1,BLUE);
    for(int i=-3;i<=3;i++){
        int x=bowling_project_x(i*(BOWL_HALF_WIDTH/5),4.5f),y=bowling_project_y(4.5f);
        drawLine(x-3,y+4,x,y-3,BLUE);drawLine(x,y-3,x+3,y+4,BLUE);
    }
    if(d->has_shot){
        for(unsigned i=1;i<=visual.last;i++){
            const BowlPoint *a=&d->path.points[i-1],*b=&d->path.points[i];
            drawLine(bowling_project_x(a->x,a->y),bowling_project_y(a->y),
                     bowling_project_x(b->x,b->y),bowling_project_y(b->y),YELLOW);
        }
    }
    bowling_cache_deck();
    for(int i=9;i>=0;i--){
        const BowlPinSprite *pin=&visual.pins[i];
        if(!pin->visible)continue;
        int px=pin->x,py=pin->y;
        if(pin->down){
            fillRect(px-5,py-4,10,3,RED);
            ui_fill_circle(px-5,py-2,2,RED);ui_fill_circle(px+5,py-2,2,RED);
        }else{
            ui_fill_circle(px,py-2,3,WHITE);ui_fill_circle(px,py-5,3,WHITE);
            fillRect(px-1,py-10,3,6,WHITE);ui_fill_circle(px,py-12,2,WHITE);
            drawHLine(px-1,py-9,3,RED);
        }
    }
    const BowlBallSprite *ball=&visual.ball;
    bowling_cache_ball(ball,visual.pins,visual.last,visual.standing);
    ui_fill_circle(ball->x,ball->y,ball->r,BLUE);
    ui_fill_circle(ball->x-(int)lroundf(ball->r*DISPLAY_X_CORRECTION/3),ball->y-ball->r/3,ball->r/5,CYAN);
    draw_pin_overview(visual.standing);
    if(complete){
        fillRect(190,106,330,17,WHITE);
        if(d->path.knocked){
            const BowlGame *before=&d->before_roll;
            char mark=bowling_roll_mark(&d->game,(int)before->frame,(int)before->ball);
            bool strike=mark=='X',spare=mark=='/';
            snprintf(text,sizeof(text),"%s%u PINS DOWN",strike?"STRIKE! ":spare?"SPARE! ":"",d->path.knocked);
        }
        else snprintf(text,sizeof(text),"%s",bowling_path_result(&d->path));
        ui_label(232,112,BLUE,text);
    }
    if(d->has_shot){
        snprintf(text,sizeof(text),"%s / Power %.2f / Hook %+.2f",bowl_labels[d->shot.label],d->shot.power,d->shot.hook);
        ui_label(14,446-BOTTOM_SAFE_MARGIN,BLUE,text);
    }else ui_label(14,446-BOTTOM_SAFE_MARGIN,BLUE,"Start with the same grip used for your training throws.");
    draw_bowling_diagnostics(d);
    if(shown->over)snprintf(text,sizeof(text),"Final score: %u / 300. Press RED/Enter to start a new game.",shown->total);
    else snprintf(text,sizeof(text),"%sframe %u / roll %u / %u pins standing",d->has_shot&&!complete?"Playing: ":"Next: ",shown->frame+1,shown->ball+1,(unsigned)__builtin_popcount(shown->standing));
    ui_label(14,460-BOTTOM_SAFE_MARGIN,BLUE,text);
}
void draw_bowling(const AppState *d){draw_bowling_frame(d,false);}
void draw_bowling_animation(const AppState *d){draw_bowling_frame(d,true);}

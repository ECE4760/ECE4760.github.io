//draw the table and remaining cups, then place the animated ball using the same projection.
#include "view.h"
#include "ui/draw.h"
#include "ui/game_hud.h"
#include "ui/sprite.h"
#include <math.h>
#include <stdlib.h>

static bool cup_mask;
//write a sprite pixel or mask it out when foreground geometry should hide the moving object.
static void cup_pixel(int x,int y,char c){if(cup_mask)ui_sprite_pixel(x,y,c);else drawPixel(x,y,c);}
static void cup_line(int x,int y,int w,char c){if(cup_mask)ui_sprite_hline(x,y,w,c);else drawHLine(x,y,w,c);}
static void cup_ellipse(int x,int y,int rx,int ry,char c){if(cup_mask)ui_sprite_ellipse(x,y,rx,ry,c);else ui_ellipse(x,y,rx,ry,c);}
//build a tapered cup from scanlines and ellipses, including its visible rim and interior.
static void draw_pong_cup(int x,int y,int w,int h){
    int base=w*3/10,lip=w/5;
    if(lip<5)lip=5;
    if(cup_mask&&!ui_sprite_intersects(x-w/2-3,y-lip,w+7,h+lip+7))return;
    //a tall tapered body, curved base, and reflection read as a standing cup.
    cup_ellipse(x+2,y+h+2,base+2,3,DARK_BLUE);
    for(int row=1;row<=h;row++){
        int half=w/2-(w/5)*row/h;
        cup_line(x-half,y+row,2*half+1,RED);
        cup_pixel(x-half,y+row,BLACK);cup_pixel(x+half,y+row,BLACK);
        if(row>lip&&row<h-3)cup_pixel(x-half+3,y+row,PINK);
        if(row==h/2||row==h*3/4)cup_line(x-half+4,y+row,2*half-7,PINK);
    }
    cup_ellipse(x,y+h,base,2,BLACK);
    //dark interior with a rounded white lip, rather than a flat red cap.
    for(int dy=-lip;dy<=lip;dy++){
        int half=(int)lroundf((w/2)*sqrtf(fmaxf(0,1-(float)(dy*dy)/(lip*lip))));
        cup_line(x-half,y+dy,2*half+1,DARK_BLUE);
    }
    cup_ellipse(x,y,w/2,lip,WHITE);
    cup_ellipse(x,y,w/2-1,lip-1,RED);
}

//the near edge extends below the viewport: focus on the far rack, not the legs.
//table, cups, crosshair, and flying ball all use this same world projection.
static float table_half(float y){return 205-110*y/3;}
static float table_scale(float y){return table_half(y)/CUP_PONG_TABLE_HALF_WIDTH;}
static int table_x(float x,float y){return 320+(int)lroundf(x*table_scale(y));}
static int table_y(float y,float h){return (int)lroundf(480-110*y-h*(68-8*y));}
//keep the pre-throw rack visible during flight so a made cup does not disappear before impact.
static unsigned rack_shown(const AppState *d){
    return d?(d->has_shot&&!toss_complete(d)?d->toss.cups_before:d->cup_pong.cups):BOWL_FULL_RACK;
}
static bool aiming(const AppState *d){return d&&!d->cup_pong.over&&(!d->has_shot||toss_complete(d));}
//sample the timed path, scale the ball with depth, and hide it once it drops inside a made cup.
static void prepare_pong_ball(const AppState *d){
    TossPoint ball={0,0,.55f,0};
    bool show=!d||!d->cup_pong.over||!toss_complete(d);
    bool flying=d&&d->has_shot&&!toss_complete(d);
    if(flying){
        ball=toss_sample(&d->toss,toss_elapsed(d));
        if(d->toss.made&&d->toss.cup>=0){
            float cx,cy;toss_cup_position((unsigned)d->toss.cup,&cx,&cy);
            if(fabsf(ball.x-cx)<.005f&&fabsf(ball.y-cy)<.005f&&ball.z<CUP_PONG_CUP_HEIGHT-.035f)show=false;
        }
    }
    int r=flying?(int)lroundf(.035f*table_scale(ball.y)/DISPLAY_X_CORRECTION):11;
    if(r<2)r=2;
    int x=flying?table_x(ball.x,ball.y):320,y=flying?table_y(ball.y,ball.z):411;
    if(x-r<24||x+r>615||y-r<88||y+r>434)show=false;
    int rx=(int)lroundf(r*DISPLAY_X_CORRECTION);
    ui_sprite_begin(ANIMATION_CUP_PONG,show?x-rx:0,show?y-r:0,show?2*rx+1:0,show?2*r+1:0);
    if(!show)return;
    ui_sprite_circle(x,y,r,WHITE,true);ui_sprite_circle(x,y,r,BLACK,false);
    if(!flying)return;
    //mask foreground cups out of the ball; the actual cups remain untouched.
    unsigned rack=rack_shown(d);unsigned index=0;
    cup_mask=true;ui_sprite_occluding(true);
    for(int row=0;row<4;row++){
        int count=4-row;float depth=CUP_PONG_RACK_BACK_Y-row*CUP_PONG_ROW_SPACING;
        for(int col=0;col<count;col++,index++){
            if(!(rack&(1u<<index))||ball.y<=depth)continue;
            float cx,cy;toss_cup_position(index,&cx,&cy);
            int top=table_y(cy,CUP_PONG_CUP_HEIGHT),bottom=table_y(cy,0);
            draw_pong_cup(table_x(cx,cy),top,(int)lroundf(.2f*table_scale(cy)),bottom-top);
        }
    }
    cup_mask=false;ui_sprite_occluding(false);
}
//draw table geometry and cups in scene order so the perspective agrees with the ball path.
static void draw_cup_pong_scene(const AppState *d){
    fillRect(24,88,592,347,LIGHT_BLUE);
    for(int y=150;y<=434;y++){
        float depth=(480-y)/110.0f;
        int half=(int)lroundf(table_half(depth));
        drawHLine(317-half,y,2*half+7,DARK_BLUE);
        drawHLine(320-half,y,2*half+1,BLUE);
        drawPixel(320-half,y,WHITE);drawPixel(320+half,y,WHITE);
    }
    drawHLine(225,150,191,WHITE);
    drawVLine(320,150,285,WHITE);
    int middle_y=table_y(1.5f,0),middle_half=(int)lroundf(table_half(1.5f));
    drawHLine(320-middle_half,middle_y,2*middle_half+1,LIGHT_BLUE);

    unsigned rack=rack_shown(d);
    for(unsigned i=0;i<10;i++){
        if(!(rack&(1u<<i)))continue;
        float x,y;toss_cup_position(i,&x,&y);
        int top=table_y(y,CUP_PONG_CUP_HEIGHT),bottom=table_y(y,0);
        draw_pong_cup(table_x(x,y),top,(int)lroundf(.2f*table_scale(y)),bottom-top);
    }
    if(aiming(d)){
        float depth=toss_cup_target_y(d->cup_pong.aim_y);
        draw_cached_aim_marker(ANIMATION_CUP_PONG,table_x(d->cup_pong.aim_x*.65f,depth),table_y(depth,CUP_PONG_CUP_HEIGHT),true);
    }
}
//choose between a full scene draw and cached ball updates, then draw the game status when requested.
void draw_cup_pong_game(const AppState *d,bool scene_only){
    static unsigned previous_rack;
    static bool previous_aim;
    unsigned rack=rack_shown(d);bool aim=aiming(d);
    prepare_pong_ball(d);
    float depth=toss_cup_target_y(d->cup_pong.aim_y);
    if(scene_only&&rack==previous_rack&&aim==previous_aim&&
       (!aim||draw_cached_aim_marker(ANIMATION_CUP_PONG,table_x(d->cup_pong.aim_x*.65f,depth),table_y(depth,CUP_PONG_CUP_HEIGHT),false))&&ui_sprite_present(false))return;
    clearLowFrame(0,WHITE);draw_cup_pong_scene(d);ui_sprite_present(true);
    draw_toss_hud(d,false);previous_rack=rack;previous_aim=aim;
}

void draw_cup_pong_view(void){
    ui_header("CUP PONG");draw_cup_pong_scene(NULL);prepare_pong_ball(NULL);ui_sprite_present(true);
    ui_label(24,446-BOTTOM_SAFE_MARGIN,BLACK,"Cup pong scene / play on the wireless ground station.");
    ui_label(24,460-BOTTOM_SAFE_MARGIN,BLUE,"Press joystick RED, Enter, BACK, or MENU to return.");
}

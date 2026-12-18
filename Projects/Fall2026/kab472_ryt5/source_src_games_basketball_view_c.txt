//project the court, hoop, and simulated ball into a perspective scene with depth masking.
#include "view.h"
#include "ui/draw.h"
#include "ui/game_hud.h"
#include "ui/sprite.h"
#include <math.h>
#include <stdlib.h>

//half-court coordinates: x=-1..1 across the baseline, z=0..1 toward
//the player. The near sidelines extend past the scene, filling the foreground.
static int court_x(float x,float z){
    int px=320+(int)lroundf(x*(180+250*z));
    return px<24?24:px>615?615:px;
}
static int court_y(float z){return 248+(int)lroundf(186*z);}
static void court_line(float x1,float z1,float x2,float z2,char color){
    //clip the projected segment, rather than clamping its endpoints: clamping
    //changes the slope and makes markings drift away from the hardwood edges.
    float ax=320+x1*(180+250*z1),bx=320+x2*(180+250*z2);
    float ay=248+186*z1,by=248+186*z2,dx=bx-ax;
    float begin=0,end=1;
    if(fabsf(dx)<1e-6f){if(ax<24||ax>615)return;}
    else{
        float a=(24-ax)/dx,b=(615-ax)/dx;
        begin=fmaxf(0,fminf(a,b));end=fminf(1,fmaxf(a,b));
        if(begin>end)return;
    }
    drawLine((int)lroundf(ax+dx*begin),(int)lroundf(ay+(by-ay)*begin),
             (int)lroundf(ax+dx*end),(int)lroundf(ay+(by-ay)*end),color);
}
static void court_arc(float cx,float cz,float rx,float rz,float begin,float end){
    float previous_x=cx+rx*cosf(begin),previous_z=cz+rz*sinf(begin);
    for(int i=1;i<=72;i++){
        float a=begin+(end-begin)*i/72;
        float x=cx+rx*cosf(a),z=cz+rz*sinf(a);
        if(previous_z>=0&&previous_z<=1&&z>=0&&z<=1)
            court_line(previous_x,previous_z,x,z,WHITE);
        previous_x=x;previous_z=z;
    }
}
static void draw_basketball(int cx,int cy,int radius){
    const float pi=3.14159265f;
    int rx=(int)lroundf(radius*DISPLAY_X_CORRECTION);
    ui_sprite_circle(cx,cy,radius,DARK_ORANGE,true);
    //clip every seam to an inset ellipse so it never crosses the outline.
    for(int dy=-radius+3;dy<=radius-3;dy++){
        float y=(float)dy/radius;
        int limit=(int)(rx*sqrtf(1-y*y))-2;
        int middle=(int)lroundf(rx*.18f*sinf(pi*y));
        int side=(int)lroundf(rx*.78f*sqrtf(1-.5f*y*y));
        if(abs(middle)<=limit)ui_sprite_pixel(cx+middle,cy+dy,BLACK);
        if(side<=limit){ui_sprite_pixel(cx-side,cy+dy,BLACK);ui_sprite_pixel(cx+side,cy+dy,BLACK);}
    }
    for(int dx=-rx+3;dx<=rx-3;dx++){
        int dy=(int)lroundf(5*sinf(pi*dx/(2*rx)));
        ui_sprite_pixel(cx+dx,cy+dy,BLACK);
    }
    ui_sprite_circle(cx,cy,radius,BLACK,false);
}
static int ball_x(float x,float y){return 320+(int)lroundf(x*(180+250*(1-y/6))/3);}
static int ball_y(float y,float h){float z=1-y/6;return (int)lroundf(248+186*z-h*(22.6f+24*z));}
static bool aiming(const AppState *d){return d&&!d->basketball.over&&(!d->has_shot||toss_complete(d));}
static bool basket_mask;
static void basket_fill(int x,int y,int w,int h,char c){if(basket_mask)ui_sprite_rect(x,y,w,h,c,true);else fillRect(x,y,w,h,c);}
static void basket_rect(int x,int y,int w,int h,char c){if(basket_mask)ui_sprite_rect(x,y,w,h,c,false);else drawRect(x,y,w,h,c);}
static void basket_line(int x,int y,int x1,int y1,char c){if(basket_mask)ui_sprite_line(x,y,x1,y1,c);else drawLine(x,y,x1,y1,c);}
static void basket_hline(int x,int y,int w,char c){if(basket_mask)ui_sprite_hline(x,y,w,c);else drawHLine(x,y,w,c);}
static void basket_ellipse(int x,int y,int rx,int ry,char c){if(basket_mask)ui_sprite_ellipse(x,y,rx,ry,c);else ui_ellipse(x,y,rx,ry,c);}
static void draw_basket(void);
//turn the simulated ball position into a screen-space sprite for the current playback time.
static void prepare_basketball(const AppState *d){
    TossPoint ball={0,0,1.8f,0};
    bool show=!d||!d->basketball.over||!toss_complete(d);
    if(d&&d->has_shot&&!toss_complete(d))ball=toss_sample(&d->toss,toss_elapsed(d));
    float scale=(180+250*(1-ball.y/6))/3;
    int r=(int)lroundf(.12f*scale/DISPLAY_X_CORRECTION);
    int x=ball_x(ball.x,ball.y),y=ball_y(ball.y,ball.z),rx=(int)lroundf(r*DISPLAY_X_CORRECTION);
    if(r<2||x-rx<24||x+rx>615||y-r<88||y+r>434)show=false;
    ui_sprite_begin(ANIMATION_BASKETBALL,show?x-rx:0,show?y-r:0,show?2*rx+1:0,show?2*r+1:0);
    if(!show)return;
    draw_basketball(x,y,r);
    if(ball.y>6){
        //only the foreground's opaque pixels hide the ball, including net strands.
        basket_mask=true;ui_sprite_occluding(true);draw_basket();
        basket_mask=false;ui_sprite_occluding(false);
    }
}
//draw the court and basket background used beneath the animated ball.
static void draw_basketball_scene(const AppState *d){
    const float pi=3.14159265f;
    fillRect(24,88,592,347,LIGHT_BLUE);

    //hardwood planks recede toward the far baseline.
    for(int y=248;y<=434;y++){
        float z=(y-248)/186.0f;
        int left=court_x(-1,z),right=court_x(1,z);
        drawHLine(left,y,right-left+1,ORANGE);
        if((y-248)%16==0)drawHLine(left,y,right-left+1,DARK_ORANGE);
    }
    for(int i=-4;i<=4;i++)court_line(i*.2f,0,i*.2f,1,DARK_ORANGE);
    //painted key, lane boundaries, and free-throw circle.
    for(int y=248;y<=court_y(.44f);y++){
        float z=(y-248)/186.0f;
        int left=court_x(-.24f,z),right=court_x(.24f,z);
        drawHLine(left,y,right-left+1,BLUE);
    }
    court_line(-.24f,0,-.24f,.44f,WHITE);
    court_line(.24f,0,.24f,.44f,WHITE);
    court_line(-.24f,.44f,.24f,.44f,WHITE);
    court_arc(0,.44f,.24f,.14f,0,2*pi);
    court_arc(0,.045f,.14f,.10f,0,pi); //restricted area under the basket
    for(int i=0;i<3;i++){
        float z=.14f+i*.075f;
        court_line(-.24f,z,-.29f,z,WHITE);court_line(.24f,z,.29f,z,WHITE);
    }
    //three-point arc with straight corner sections, then the half-court line.
    court_line(-.76f,0,-.76f,.045f,WHITE);
    court_line(.76f,0,.76f,.045f,WHITE);
    court_arc(0,.045f,.76f,.70f,0,pi);
    court_line(-1,1,1,1,WHITE);
    court_arc(0,1.04f,.23f,.17f,pi,2*pi);
    court_line(-1,0,1,0,WHITE);
    //use the same scanline projection as the surface for an exact edge outline.
    for(int y=248;y<=434;y++){
        float z=(y-248)/186.0f;
        drawPixel(court_x(-1,z),y,WHITE);drawPixel(court_x(1,z),y,WHITE);
    }

    draw_basket();
    if(aiming(d))draw_cached_aim_marker(ANIMATION_BASKETBALL,ball_x(d->basketball.aim_x*1.8f,6),179,true);
}
static void draw_basket(void){
    //backboard and rim share the simulation's depth and height projection.
    basket_fill(317,158,6,91,DARK_BLUE);
    basket_line(306,248,334,248,DARK_BLUE);
    basket_fill(268,151,104,31,WHITE);
    basket_rect(268,151,104,31,BLUE);basket_rect(271,154,98,25,BLUE);
    basket_rect(304,161,32,17,RED);
    basket_fill(313,177,14,4,RED);
    for(int i=-3;i<=3;i++)basket_line(320+i*8,185,320+i*4,211,WHITE);
    for(int y=190;y<=208;y+=6){
        int half=23-(y-185)/3;basket_hline(320-half,y,2*half+1,WHITE);
    }
    basket_line(292,182,306,211,WHITE);basket_line(348,182,334,211,WHITE);
    basket_ellipse(320,211,14,2,WHITE);
    basket_ellipse(320,179,24,5,RED);
    basket_ellipse(320,180,24,5,RED);
    basket_ellipse(320,181,22,4,ORANGE);

}
//update the ball against the cached scene and include the shared toss hud on full interface draws.
void draw_basketball_game(const AppState *d,bool scene_only){
    static bool previous_aim;
    bool aim=aiming(d);
    prepare_basketball(d);
    if(scene_only&&aim==previous_aim&&
       (!aim||draw_cached_aim_marker(ANIMATION_BASKETBALL,ball_x(d->basketball.aim_x*1.8f,6),179,false))&&ui_sprite_present(false))return;
    clearLowFrame(0,WHITE);draw_basketball_scene(d);ui_sprite_present(true);
    draw_toss_hud(d,true);previous_aim=aim;
}

void draw_basketball_view(void){
    ui_header("BASKETBALL");draw_basketball_scene(NULL);prepare_basketball(NULL);ui_sprite_present(true);
    ui_label(24,446-BOTTOM_SAFE_MARGIN,BLACK,"Basketball scene / play on the wireless ground station.");
    ui_label(24,460-BOTTOM_SAFE_MARGIN,BLUE,"Press joystick RED, Enter, BACK, or MENU to return.");
}


//translate joystick directions and select events into navigation, aiming, calibration, and throws.
#include "app/app.h"
#include "app/input.h"
#include "app/input_source.h"
#include "ui/settings.h"
#include "games/bowling/collection.h"
#include "games/session.h"
#include "pico/stdlib.h"
#include <math.h>

#define JOY_CENTER 2048.0f
#define JOY_DEADZONE 256.0f
#define JOY_SPEED 1.5f
#define JOY_DIRECTION -1.0f //controller rotated 180 degrees for antenna placement
#define JOY_Y_DIRECTION 1.0f //rotated mounting: higher ADC values move down
static uint64_t joystick_last,menu_repeat;
static int menu_direction;

void app_input_init(uint64_t now){
    joystick_last=now;
    menu_repeat=0;
    menu_direction=0;
}
static float joystick_axis(unsigned channel){
    return source_axis(channel)-JOY_CENTER;
}
void app_update_input(uint64_t now) {
    game_update_turn();
    if(now-joystick_last<10000)return;
    float dt=fminf((now-joystick_last)*1e-6f,0.02f);
    joystick_last=now;
    if(!source_connected())return;
    bool select=source_take_select();
    if(select){
        if(app.view==PLAYER_SETUP_VIEW||app.view==RESULTS_VIEW){app_command("");return;}
        if(app.view==BOWLING_TUNING_VIEW&&app.collecting){collection_select();return;}
        if(app.view==BOWLING_TUNING_VIEW&&app.tuning_index==7){app_command("COLLECT");return;}
        if(game_view(app.view)){
            if(game_over(&app)&&!app_playback_active())app_command("NEWGAME");
            else if(app.state==NEED_CAL)app_command("CAL");
            else if(app.state==READY||app.state==BAD_CAPTURE||app.state==PLAYING)app_command("THROW");
            return;
        }
        if(app.view==HOME_VIEW||(app.view==BASKETBALL_VIEW||app.view==CUP_PONG_VIEW)||app.view==QUIT_VIEW){app_command("");return;}
        if(app.view==SETTINGS_VIEW){app_command("");return;}
    }
    if(app.view==PLAYER_SETUP_VIEW){
        float x=JOY_DIRECTION*joystick_axis(0),y=JOY_Y_DIRECTION*joystick_axis(1);
        int direction=fmaxf(fabsf(x),fabsf(y))>900?(fabsf(y)>fabsf(x)?(y>0?1:-1):(x>0?1:-1)):0;
        if(!direction){menu_direction=0;return;}
        if(direction!=menu_direction||now>=menu_repeat){
            menu_repeat=now+(direction!=menu_direction?400000:180000);menu_direction=direction;
            mutex_enter_blocking(&app_lock);app.player_choice=1+(app.player_choice-1+(direction>0?1:4))%5;mutex_exit(&app_lock);
        }
        return;
    }
    if(app.view==SETTINGS_VIEW||app.view==BOWLING_TUNING_VIEW){
        float x=JOY_DIRECTION*joystick_axis(0),y=JOY_Y_DIRECTION*joystick_axis(1);
        int direction=fmaxf(fabsf(x),fabsf(y))>900?(fabsf(x)>fabsf(y)?(x>0?1:2):(y>0?3:4)):0;
        if(!direction){menu_direction=0;return;}
        if(direction!=menu_direction||now>=menu_repeat){
            menu_repeat=now+(direction!=menu_direction?400000:180000);menu_direction=direction;
            if(app.view==SETTINGS_VIEW){
                if(direction>=3){mutex_enter_blocking(&app_lock);app.settings_index^=1;mutex_exit(&app_lock);}
            }else if(app.state!=COUNTDOWN&&app.state!=RECORDING&&app.state!=CALIBRATING){
                if(app.collecting){
                    if(app.collection_review&&!app.collection_saving){
                        if(direction>=3){mutex_enter_blocking(&app_lock);app.collection_row=(app.collection_row+(direction==3?1:COLLECTION_ROWS-1))%COLLECTION_ROWS;mutex_exit(&app_lock);}
                        else collection_adjust(direction==1?1:-1);
                    }
                }else if(direction>=3){mutex_enter_blocking(&app_lock);app.tuning_index=(app.tuning_index+(direction==3?1:7))%8;mutex_exit(&app_lock);}
                else if(app.tuning_index<7)tuning_adjust(direction==1?1:-1);
            }
        }
        return;
    }
    if(app.view==HOME_VIEW){
        float x=JOY_DIRECTION*joystick_axis(0),y=JOY_Y_DIRECTION*joystick_axis(1);
        int direction=0;
        if(fmaxf(fabsf(x),fabsf(y))>900)
            direction=fabsf(x)>fabsf(y)?(x>0?1:2):(y>0?3:4);
        if(!direction){menu_direction=0;return;}
        if(direction!=menu_direction || now>=menu_repeat){
            bool first=direction!=menu_direction;
            menu_direction=direction;menu_repeat=now+(first?400000:180000);
            //spatial navigation: three game tiles above Settings and Quit.
            static const unsigned next[4][5]={
                {1,2,2,4,4}, {0,0,1,3,3}, {3,3,4,3,4}, {0,1,2,0,2}
            };
            mutex_enter_blocking(&app_lock);app.menu_index=next[direction-1][app.menu_index];mutex_exit(&app_lock);
        }
        return;
    }
    menu_direction=0;
    if(toss_view(app.view)){
        if(game_over(&app)||app_playback_active())return;
        if(app.state!=READY&&app.state!=BAD_CAPTURE&&app.state!=PLAYING)return;
        float x=JOY_DIRECTION*joystick_axis(0),y=JOY_Y_DIRECTION*joystick_axis(1);
        if(fabsf(x)<=JOY_DEADZONE&&fabsf(y)<=JOY_DEADZONE)return;
        mutex_enter_blocking(&app_lock);
        TossGame *g=app.view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
        if(fabsf(x)>JOY_DEADZONE)g->aim_x=fmaxf(-1,fminf(1,g->aim_x+x/2048*dt*.8f));
        if(app.view==CUP_PONG_VIEW&&fabsf(y)>JOY_DEADZONE)g->aim_y=fmaxf(0,fminf(1,g->aim_y-y/2048*dt*.7f));
        mutex_exit(&app_lock);return;
    }
    if(app.view!=BOWLING_VIEW||app.game.over)return;
    bool finished=app.state==PLAYING && app.path.count &&
        (now-app.animation_start)*1e-6f>=app.path.duration;
    if(app.state!=READY && app.state!=BAD_CAPTURE && !finished)return;
    float delta=joystick_axis(0);
    if(fabsf(delta)<=JOY_DEADZONE)return;
    float velocity=JOY_DIRECTION*copysignf((fabsf(delta)-JOY_DEADZONE)/(2048.0f-JOY_DEADZONE),delta);
    mutex_enter_blocking(&app_lock);
    app.tuning.start_x=fmaxf(-BOWL_START_LIMIT,fminf(BOWL_START_LIMIT,app.tuning.start_x+velocity*JOY_SPEED*dt));
    app.has_shot=false;app.state=READY;
    mutex_exit(&app_lock);
}

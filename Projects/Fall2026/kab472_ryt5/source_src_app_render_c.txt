//draw snapshots of application state on the display core and update only the regions that changed.
#include "app/app.h"
#include "games/bowling/view.h"
#include "games/basketball/view.h"
#include "games/cup_pong/view.h"
#include "games/session.h"
#include "ui/menu.h"
#include "ui/settings.h"
#include "ui/draw.h"
#include "ui/game_hud.h"
#include "pico/stdlib.h"
#include <string.h>
#include <stdio.h>

static AppState screen;
static bool capture_state(int state){return state==CALIBRATING||state==COUNTDOWN||state==RECORDING;}
static void draw_game_update(const AppState *d){
    if(d->view==BASKETBALL_VIEW)draw_basketball_game(d,true);
    else if(d->view==CUP_PONG_VIEW)draw_cup_pong_game(d,true);
    else draw_bowling_animation(d);
}

static const char *footer_hint(const AppState *d){
    if(!d->wireless_connected)return "Waiting for controller / power on handheld Pico W";
    if(game_view(d->view)){
        if(!d->sensor_ok||d->state==SENSOR_ERROR)
            return d->view==BOWLING_TUNING_VIEW?"Wi-Fi linked / Check controller IMU / UP + RED: Settings":
                "Wi-Fi linked / Check controller IMU / UP + RED: menu";
        if(d->state==CALIBRATING||d->state==COUNTDOWN||d->state==RECORDING)
            return d->view==BOWLING_TUNING_VIEW?"Wi-Fi linked / Follow capture cues / UP + RED: Settings":
                "Wi-Fi linked / Follow capture cues / UP + RED: menu";
    }
    if(game_view(d->view)&&d->view!=BOWLING_TUNING_VIEW)
        return "Wi-Fi / USB: MENU / SETTINGS / NEWGAME / SCORE / UP + RED: menu";
    switch(d->view){
        case PLAYER_SETUP_VIEW:return "Joystick: player count / RED: start / hold: back";
        case RESULTS_VIEW:return "RED: new match / hold: main menu";
        case HOME_VIEW:return "Wi-Fi linked / Joystick: choose / RED: select";
        case SETTINGS_VIEW:return "Wi-Fi linked / UP/DOWN: choose / RED: select / hold: menu";
        case BASKETBALL_VIEW:case CUP_PONG_VIEW:
            if(!d->is_calibrated)return "Wi-Fi linked / RED: calibrate / UP + RED: menu";
            if(game_over(d))return "Wi-Fi linked / RED: new game after playback / hold: menu";
            return "Wi-Fi linked / Joystick: aim / RED: throw / hold: menu";
        case QUIT_VIEW:return "Wi-Fi linked / RED: play again / USB: MENU";
        case BOWLING_TUNING_VIEW:
            if(d->collecting&&d->collection_saving)return "Wi-Fi linked / Saving sample / wait for PC confirmation";
            if(d->collecting&&d->collection_review)return "Wi-Fi / UP/DOWN: choose / LEFT/RIGHT: edit / hold: Settings";
            if(d->tuning_index==7&&!d->collecting)return "Wi-Fi / RED: start collection / hold: Settings";
            if(!d->is_calibrated)return "Wi-Fi / RED: calibrate / hold: Settings";
            return "Wi-Fi / RED: capture / hold: Settings / USB: SET";
        case BOWLING_VIEW:
            if(!d->is_calibrated)return "Wi-Fi linked / RED: calibrate / UP + RED: menu";
            if(d->game.over)return "Wi-Fi linked / RED: new game after playback / hold: menu";
            return "Wi-Fi linked / RED: bowl when ready / UP + RED: menu";
    }
    return "Wi-Fi linked";
}

static void draw_footer(const AppState *d){
    fillRect(0,460,640,20,WHITE);
    ui_label(14,462,d->wireless_connected?BLUE:RED,footer_hint(d));
}
void app_render_loop(void){
    uint64_t rendered_at=0;bool rendered=false,was_animating=false;
    while(true){
        if(!draw_start_signal()){tight_loop_contents();continue;}
        uint64_t frame_now=time_us_64();
        if(rendered&&frame_now-rendered_at<33333)continue;
        mutex_enter_blocking(&app_lock);
        bool capture_cue=false,capture_counts=false,raw_count=false;
        bool selection=false,tuning_panel=false;
        unsigned old_selection=0;
        if(rendered&&screen.view==app.view){
            unsigned *old=NULL,*next=NULL;
            if(app.view==HOME_VIEW){old=&screen.menu_index;next=&app.menu_index;}
            else if(app.view==SETTINGS_VIEW){old=&screen.settings_index;next=&app.settings_index;}
            else if(app.view==PLAYER_SETUP_VIEW){old=&screen.player_choice;next=&app.player_choice;}
            if(old){old_selection=*old;selection=*old!=*next;*old=*next;}
            if(app.view==BOWLING_TUNING_VIEW){
                tuning_panel=screen.tuning_index!=app.tuning_index||screen.collection_row!=app.collection_row||
                    screen.collection_label!=app.collection_label||screen.collection_saving!=app.collection_saving;
                screen.tuning_index=app.tuning_index;screen.collection_row=app.collection_row;
                screen.collection_label=app.collection_label;screen.collection_saving=app.collection_saving;
            }
        }
        if(rendered&&screen.view==app.view&&game_view(app.view)){
            if(!screen.has_shot&&!app.has_shot&&(capture_state(screen.state)||capture_state(app.state))){
                capture_cue=screen.state!=app.state||screen.phase!=app.phase||screen.countdown!=app.countdown;
                capture_counts=screen.samples!=app.samples||screen.errors!=app.errors||screen.missed!=app.missed||screen.rail!=app.rail;
                //these fields have their own small text regions. Exclude them
                //from the scenery comparison without allocating another snapshot.
                screen.state=app.state;screen.phase=app.phase;screen.countdown=app.countdown;
                screen.samples=app.samples;screen.errors=app.errors;screen.missed=app.missed;screen.rail=app.rail;
            }
            if(app.view==BOWLING_TUNING_VIEW){
                raw_count=screen.collection_raw!=app.collection_raw;
                screen.collection_raw=app.collection_raw;
            }
        }
        bool aiming=rendered&&screen.view==BOWLING_VIEW&&app.view==BOWLING_VIEW&&
            !screen.has_shot&&!app.has_shot&&screen.tuning.start_x!=app.tuning.start_x;
        //start position is rendered by the sprite updater, not the static UI.
        if(aiming)screen.tuning.start_x=app.tuning.start_x;
        if(rendered&&screen.view==app.view&&(app.view==BASKETBALL_VIEW||app.view==CUP_PONG_VIEW)){
            TossGame *old=app.view==BASKETBALL_VIEW?&screen.basketball:&screen.cup_pong;
            const TossGame *next=app.view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
            aiming=old->aim_x!=next->aim_x||old->aim_y!=next->aim_y;
            old->aim_x=next->aim_x;old->aim_y=next->aim_y;
        }
        bool changed=!rendered||memcmp(&screen,&app,sizeof(screen))!=0;
        memcpy(&screen,&app,sizeof(screen));mutex_exit(&app_lock);
        if(!changed&&(capture_cue||capture_counts||raw_count||selection||tuning_panel)){
            if(aiming)draw_game_update(&screen);
            if(selection){
                if(screen.view==HOME_VIEW)draw_menu_selection(&screen,old_selection);
                else if(screen.view==SETTINGS_VIEW)draw_settings_selection(&screen);
                else draw_player_setup_selection(&screen,old_selection);
            }
            if(tuning_panel)draw_bowling_tuning_panel(&screen);
            if(screen.view==BOWLING_VIEW)draw_bowling_capture(&screen,capture_cue,capture_counts);
            else if(screen.view==BOWLING_TUNING_VIEW){
                draw_bowling_tuning_capture(&screen,capture_cue,capture_counts);
                if(raw_count)draw_bowling_tuning_raw(&screen);
            }else if(capture_cue)draw_toss_capture_status(&screen);
            if(capture_cue||tuning_panel)draw_footer(&screen);
            rendered_at=frame_now;continue;
        }
        //tuning is static; each playable game advances its own captured path.
        bool animating=game_view(screen.view)&&screen.view!=BOWLING_TUNING_VIEW&&screen.has_shot&&
            (frame_now<screen.animation_start||(frame_now-screen.animation_start)*1e-6f<game_duration(&screen));
        if(!changed&&!animating&&!was_animating&&!aiming)continue;
        bool scene_only=!changed&&((animating&&was_animating)||aiming);
        was_animating=animating;rendered=true;rendered_at=frame_now;
        if(scene_only){
            draw_game_update(&screen);
            continue;
        }
        switch(screen.view){
            case PLAYER_SETUP_VIEW: draw_player_setup(&screen);break;
            case RESULTS_VIEW: draw_multiplayer_results(&screen);break;
            case HOME_VIEW: draw_menu(&screen); break;
            case BOWLING_TUNING_VIEW: draw_bowling_tuning(&screen); break;
            case SETTINGS_VIEW: draw_settings(&screen); break;
            case BOWLING_VIEW: draw_bowling(&screen); break;
            case BASKETBALL_VIEW: draw_basketball_game(&screen,false); break;
            case CUP_PONG_VIEW: draw_cup_pong_game(&screen,false); break;
            case QUIT_VIEW: draw_quit(&screen); break;
        }
        draw_footer(&screen);
    }
}

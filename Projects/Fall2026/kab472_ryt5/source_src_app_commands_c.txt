//parse terminal commands and dispatch them to the same game and menu actions used by the controller.
#include "app/app.h"
#include "app/input_source.h"
#include "games/bowling/view.h"
#include "games/bowling/session.h"
#include "games/bowling/collection.h"
#include "games/session.h"
#include "ui/menu.h"
#include "ui/settings.h"
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include <stdio.h>
#include <string.h>

void app_help(void){
    puts("# SPORTS_GROUND / Pico W / Handheld links automatically. DIAG shows network and peer.");
    puts("# Short RED: select, calibrate, or throw. Joystick UP + RED: menu/cancel. Watch VGA cues.");
    puts("# Ground audio: MUTE / UNMUTE / VOLUME 0-100 via USB. DAC VoutA GP5/6/7.");
    puts("# DIAG: Wi-Fi/UDP counters, VGA activity, and last received joystick values.");
    puts("# PICO SPORTS: USB terminal controls the VGA menus. W/S then Enter, or 1-5.");
    puts("# 1 BOWLING | 2 BASKETBALL | 3 CUP PONG | 4 SETTINGS | 5 QUIT");
    puts("# Choose a game, then 1-5 players and Enter/START. One controller, alternating turns.");
    puts("# Basketball: 10 shots, 2 points per basket. Cup pong: clear 10 cups in 20 throws.");
    puts("# Joystick aims; cup pong UP/DOWN sets target depth. Medium power reaches target.");
    puts("# MENU: game menu | BACK: previous screen | SETTINGS: tuning | QUIT: stop session");
    puts("# TUNE: top-down bowling tuning, joystick edits parameters, no scoring.");
    puts("# Bowling: CAL (+Z up, still 3s), then Enter/THROW. REPLAY repeats last path.");
    puts("# Capture: Hold RED during motion (0.2-3s); release to finish.");
    puts("# Joystick Vy ADC0: horizontal/start; Vx ADC1: vertical; RED GP14: menu select.");
    puts("# SET start_x -0.5 | SET aim_deg 1 | SET hook_gain 1.5 | SET speed_gain 1.1");
    puts("# SET friction 0.12 | SET hook_start 9 | SET randomness 0 | RESET defaults");
    puts("# Ten frames with strike/spare bonuses. NEWGAME resets the match; SCORE prints the scorecard.");
}
void app_command(const char *input){
    game_update_turn();
    //normalize the command word; settings handles parameter names.
    char normalized[128];
    size_t length=strlen(input);
    if(length>=sizeof(normalized))length=sizeof(normalized)-1;
    memcpy(normalized,input,length);normalized[length]=0;
    for(size_t i=0;i<length&&normalized[i]!=' ';i++)
        if(normalized[i]>='a'&&normalized[i]<='z')normalized[i]-='a'-'A';
    const char *line=normalized;
    if(collection_command(line))return;
    if(app.collecting&&app.collection_saving){puts("ERR,Waiting for PC save; keep logger running");return;}
    if(!strcmp(line,"DIAG")){
        source_debug();
        return;
    }
    bool busy=app.state==RECORDING||app.state==COUNTDOWN||app.state==CALIBRATING;
    //navigation may cancel a pending capture; never leave acquisition running behind a menu.
    bool home=!strcmp(line,"MENU")||!strcmp(line,"HOME");
    bool quit=!strcmp(line,"QUIT")||!strcmp(line,"Q")||(app.view==HOME_VIEW&&!strcmp(line,"5"));
    bool settings=!strcmp(line,"SETTINGS")||(app.view==HOME_VIEW&&!busy&&!strcmp(line,"4"));
    if(home||quit||settings||!strcmp(line,"BACK")){
        if(busy||app.view==BOWLING_TUNING_VIEW||app.turn_pending)source_request(OP_STOP);
        if(app.turn_pending){mutex_enter_blocking(&app_lock);app.has_shot=false;mutex_exit(&app_lock);}
        game_update_turn();
        mutex_enter_blocking(&app_lock);
        game_store_player();
        if(busy){app.state=calibrated?READY:NEED_CAL;app.has_shot=false;}
        if(app.view==BOWLING_TUNING_VIEW){app.collecting=false;collection_cancel();app.has_shot=false;app.state=calibrated?READY:NEED_CAL;}
        if(!strcmp(line,"BACK")&&app.view==BOWLING_TUNING_VIEW)app.view=SETTINGS_VIEW;
        else if(settings){app.return_view=game_view(app.view)?app.view:HOME_VIEW;app.view=SETTINGS_VIEW;}
        else if(!strcmp(line,"BACK")&&app.view==SETTINGS_VIEW)app.view=app.return_view;
        else app.view=quit?QUIT_VIEW:HOME_VIEW;
        mutex_exit(&app_lock);puts("OK,navigation");return;
    }
    if(app.collecting&&strcmp(line,"CAL")&&strcmp(line,"THROW")&&line[0]&&strcmp(line,"STOP")&&strcmp(line,"INFO")&&strcmp(line,"HELP")&&!(app.collection_review&&(!strncmp(line,"SET ",4)||!strcmp(line,"RESET")||!strcmp(line,"REPLAY")))){puts("ERR,Use collection controls; review parameters after capture");return;}
    if(app.view==PLAYER_SETUP_VIEW){if(menu_handle_command(line))return;puts("ERR,Choose 1-5 players then Enter/START");return;}
    if(!strcmp(line,"NEWGAME")){
        source_request(OP_STOP);
        mutex_enter_blocking(&app_lock);
        game_reset();
        mutex_exit(&app_lock);puts("OK,new_game");return;
    }
    if(!strcmp(line,"SCORE")){
        const MultiplayerGame *m=game_players(&app);
        if(m->initialized){for(unsigned i=0;i<m->count;i++)printf("PLAYER,%u,score=%u\n",i+1,(app.view==BOWLING_VIEW||app.selected_game==BOWLING_VIEW&&app.view==RESULTS_VIEW)?m->bowling[i].total:m->toss[i].score);}
        if(toss_view(app.view)){
            const TossGame *g=app.view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
            printf("SCORE,game=%s,score=%u,attempts=%u,remaining=%u,over=%u\n",
                app.view==BASKETBALL_VIEW?"basketball":"cup_pong",g->score,g->attempts,
                app.view==BASKETBALL_VIEW?BASKETBALL_SHOTS-g->attempts:(unsigned)__builtin_popcount(g->cups),g->over);return;
        }
        printf("SCORE,total=%u,frame=%u,roll=%u,over=%u\n",app.game.total,app.game.frame+1,app.game.ball+1,app.game.over);
        for(int f=0;f<10;f++)printf("FRAME,%d,%c,%c,%c,total=%d\n",f+1,bowling_roll_mark(&app.game,f,0),bowling_roll_mark(&app.game,f,1),f==9?bowling_roll_mark(&app.game,f,2):' ',app.game.cumulative[f]);
        puts("OK,scorecard");return;
    }
    if(busy){
        if(!strcmp(line,"STOP")){
            source_request(OP_STOP);
            mutex_enter_blocking(&app_lock);app.state=READY;mutex_exit(&app_lock);
            puts("OK,capture_cancelled");
        }
        return;
    }
    if(!strcmp(line,"TUNE") || (app.view==SETTINGS_VIEW&&!line[0])){
        if(app.turn_pending){mutex_enter_blocking(&app_lock);app.has_shot=false;mutex_exit(&app_lock);game_update_turn();}
        if(!line[0]&&app.view==SETTINGS_VIEW&&app.settings_index==1){app_command("BACK");return;}
        source_request(OP_STOP);
        mutex_enter_blocking(&app_lock);
        app.view=BOWLING_TUNING_VIEW;app.tuning_index=0;
        app.state=calibrated?READY:NEED_CAL;
        if(app.has_shot)bowling_tuning_simulate();
        mutex_exit(&app_lock);puts("OK,bowling tuning / no scoring");return;
    }
    if(menu_handle_command(line))return;
    if(!strcmp(line,"INFO")){printf("BOWL,1,%u,%u\n",healthy,calibrated);return;}
    if(!strcmp(line,"STOP")){puts("OK,idle");return;}
    if(!strcmp(line,"HELP")){app_help();puts("OK,help");return;}
    if(!strcmp(line,"CAL")) {
        if(!healthy){puts("ERR,sensor");return;}
        mutex_enter_blocking(&app_lock);if(!game_view(app.view))app.view=BOWLING_VIEW;app.state=CALIBRATING;app.has_shot=false;app.is_calibrated=false;mutex_exit(&app_lock);
        source_request(OP_CAL);puts("ACK,CAL - Keep controller +Z up and still; watch VGA.");return;
    }
    if(!line[0]||!strcmp(line,"THROW")) {
        if(app.collecting&&(app.collection_review||collection_total()>=20)){puts("ERR,Review sample or finish session first");return;}
        if(app.collecting){mutex_enter_blocking(&app_lock);collection_cancel();mutex_exit(&app_lock);}
        if(!game_view(app.view)){puts("ERR,Select a game from MENU first");return;}
        if(app.view!=BOWLING_TUNING_VIEW&&app_playback_active()){puts("ERR,Wait for shot animation to finish");return;}
        if(game_over(&app)){app_command("NEWGAME");return;}
        if(!healthy||!calibrated){puts("ERR,Send CAL first with sensor level +Z up");return;}
        mutex_enter_blocking(&app_lock);
        app.has_shot=false;app.samples=app.errors=app.missed=app.rail=0;
        app.state=RECORDING;app.phase=1;app.countdown=0;
        mutex_exit(&app_lock);
        puts("ACK,THROW - Hold red button during motion; release to finish (0.2 to 3 seconds).");stdio_flush();
        source_request(OP_THROW);
        return;
    }
    if(toss_view(app.view)&&(!strcmp(line,"REPLAY")||!strncmp(line,"SET ",4)||!strcmp(line,"RESET"))){
        puts("ERR,Bowling tuning commands: open SETTINGS / TUNE first");return;
    }
    if(settings_handle_command(line))return;
    puts("ERR,unknown command, out-of-range value, or no recorded throw");
}

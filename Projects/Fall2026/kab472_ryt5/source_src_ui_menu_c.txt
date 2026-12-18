//render navigation, player-count selection, and final standings; route menu commands into game actions.
#include "menu.h"
#include "app/app.h"
#include "ui/draw.h"
#include "ui/players.h"
#include "games/session.h"
#include <stdio.h>
#include <string.h>

static void menu_frame(void){
    clearLowFrame(0,WHITE);
    ui_title(24,22,BLUE,"PICO SPORTS");
    ui_label(26,56,BLACK,"because ECEs can have fun too!");
    drawHLine(24,78,592,LIGHT_BLUE);
}
static void menu_footer(void){
    drawHLine(24,454-BOTTOM_SAFE_MARGIN,592,LIGHT_BLUE);
    ui_label(26,468-BOTTOM_SAFE_MARGIN,BLUE,"Pico W + MPU6050 / Joystick + USB keyboard / VGA");
}
static void draw_menu_choice(const AppState *d,unsigned i,bool highlight_only){
    if(highlight_only){
        if(i<3)ui_button_highlight(24+i*204,126,184,142,d->menu_index==i);
        else ui_button_highlight(i==3?24:330,292,286,64,d->menu_index==i);
        return;
    }
    const char *names[]={"1  BOWLING","2  BASKETBALL","3  CUP PONG"};
    if(i<3){
        int x=24+i*204;
        ui_button(x,126,184,142,names[i],i==0?"10 frames":i==1?"10-shot challenge":"10 cups / 20 throws",d->menu_index==(unsigned)i);
        if(i==0){
            ui_fill_circle(x+76,186,16,BLUE);
            for(int j=0;j<3;j++){
                ui_fill_circle(x+117+j*10,178,4,BLUE);
                fillRect(x+113+j*10,183,8,18,BLUE);
            }
        }else if(i==1){
            ui_circle(x+90,187,23,ORANGE);drawVLine(x+90,164,46,ORANGE);
            drawHLine(x+73,187,35,ORANGE);
        }else{
            for(int j=0;j<3;j++)drawRect(x+63+j*22,172,18,30,BLUE);
            ui_fill_circle(x+95,158,5,ORANGE);
        }
    }
    else if(i==3)ui_button(24,292,286,64,"4  SETTINGS","Aim, power, curve, calibration",d->menu_index==3);
    else if(i==4)ui_button(330,292,286,64,"5  QUIT","Stop this session",d->menu_index==4);
}
void draw_menu_selection(const AppState *d,unsigned old){
    draw_menu_choice(d,old,true);draw_menu_choice(d,d->menu_index,true);
}
void draw_menu(const AppState *d){
    menu_frame();
    ui_label(26,100,BLUE,"CHOOSE YOUR GAME");
    for(unsigned i=0;i<5;i++)draw_menu_choice(d,i,false);
    ui_label(26,386,BLACK,"Joystick: left/right across tiles; up/down changes row.");
    ui_label(26,400,BLACK,"Press joystick RED to select the highlighted option.");
    ui_label(26,416,BLACK,"USB keyboard: W/S + Enter, or 1-5, also works.");
    ui_label(26,434,d->sensor_ok?BLUE:RED,
          !d->wireless_connected?"Controller offline / IMU status unknown":
          d->sensor_ok?
          d->is_calibrated?"Controller calibrated / ready":"Select a game, then RED or CAL to calibrate":"IMU unavailable / check wiring and reboot");
    menu_footer();
}
void draw_quit(const AppState *d){
    (void)d;menu_frame();
    ui_title(24,110,BLUE,"THANKS FOR PLAYING");
    ui_label(26,170,BLACK,"Session stopped. It is safe to close the USB terminal.");
    ui_label(26,196,BLACK,"Settings remain in RAM until reboot.");
    ui_button(24,290,592,64,"PLAY AGAIN","Press RED, Enter or type MENU",true);
    menu_footer();
}
bool menu_handle_command(const char *line){
    if(app.view==PLAYER_SETUP_VIEW){
        if(!strcmp(line,"W")||!strcmp(line,"S")){
            mutex_enter_blocking(&app_lock);app.player_choice=1+(app.player_choice-1+(!strcmp(line,"W")?4:1))%5;mutex_exit(&app_lock);return true;
        }
        if(strlen(line)==1&&line[0]>='1'&&line[0]<='5'){
            mutex_enter_blocking(&app_lock);app.player_choice=line[0]-'0';mutex_exit(&app_lock);return true;
        }
        if(!line[0]||!strcmp(line,"START")){
            mutex_enter_blocking(&app_lock);game_start_players(app.player_choice);mutex_exit(&app_lock);puts("OK,players started");return true;
        }
    }
    if(app.view==RESULTS_VIEW&&(!line[0]||!strcmp(line,"THROW"))){app_command("NEWGAME");return true;}
    if(app.view==HOME_VIEW){
        if(!strcmp(line,"W")||!strcmp(line,"S")){
            mutex_enter_blocking(&app_lock);app.menu_index=(app.menu_index+(!strcmp(line,"W")?4:1))%5;mutex_exit(&app_lock);
            puts("OK,selection");return true;
        }
        int choice=!line[0]?(int)app.menu_index:strlen(line)==1&&line[0]>='1'&&line[0]<='5'?line[0]-'1':-1;
        if(choice>=0){
            mutex_enter_blocking(&app_lock);
            app.menu_index=(unsigned)choice;
            if(choice==0){
                game_choose_players(BOWLING_VIEW);
            }else if(choice<3){
                game_choose_players(choice==1?BASKETBALL_VIEW:CUP_PONG_VIEW);
            }else if(choice==3){
                app.return_view=HOME_VIEW;app.view=SETTINGS_VIEW;
            }
            else app.view=QUIT_VIEW;
            mutex_exit(&app_lock);puts("OK,selected");return true;
        }
    }else if(!line[0]&&app.view==QUIT_VIEW){
        mutex_enter_blocking(&app_lock);app.view=HOME_VIEW;mutex_exit(&app_lock);puts("OK,menu");return true;
    }
    return false;
}

static void draw_player_choice(const AppState *d,unsigned i,bool highlight_only){
    if(highlight_only){ui_button_highlight(24,126+(i-1)*52,592,44,d->player_choice==i);return;}
    char title[20];snprintf(title,sizeof(title),"%u PLAYER%s",i,i==1?"":"S");
    ui_button(24,126+(i-1)*52,592,44,title,"",d->player_choice==i);
}
void draw_player_setup_selection(const AppState *d,unsigned old){
    draw_player_choice(d,old,true);draw_player_choice(d,d->player_choice,true);
}
void draw_player_setup(const AppState *d){
    clearLowFrame(0,WHITE);ui_title(24,24,BLUE,"PLAYERS");
    const char *name=d->selected_game==BOWLING_VIEW?"BOWLING":d->selected_game==BASKETBALL_VIEW?"BASKETBALL":"CUP PONG";
    ui_label(26,70,BLUE,name);ui_label(26,100,BLACK,"Choose 1 to 5 players / one shared controller");
    for(unsigned i=1;i<=5;i++)draw_player_choice(d,i,false);
    ui_label(26,406,BLUE,"Joystick: choose / click RED: start / hold: back");
    ui_label(26,427,BLACK,"Same count resumes progress. NEWGAME resets all players.");
}
void draw_multiplayer_results(const AppState *d){
    clearLowFrame(0,WHITE);ui_title(24,24,BLUE,"RESULTS");
    const MultiplayerGame *m=game_players(d);unsigned best=0;
    for(unsigned i=0;i<m->count;i++){unsigned score=d->selected_game==BOWLING_VIEW?m->bowling[i].total:m->toss[i].score;if(score>best)best=score;}
    for(unsigned i=0;i<m->count;i++){
        unsigned score=d->selected_game==BOWLING_VIEW?m->bowling[i].total:m->toss[i].score;
        int y=100+(int)i*52;char color=ui_player_color(i),line[40];
        drawRect(24,y,592,44,color);
        if(score==best)drawRect(26,y+2,588,40,color);
        snprintf(line,sizeof(line),"PLAYER %u   %u",i+1,score);ui_title(40,y+10,color,line);
        if(score==best)ui_label(470,y+18,color,"WINNER");
    }
    ui_label(26,402,BLUE,"Tied highest scores share the win.");
    ui_label(26,428,BLACK,"Click RED: play again / hold RED: main menu");
}

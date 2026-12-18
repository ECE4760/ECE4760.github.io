//coordinate game selection, throw results, and separate player state for each sport.
#include "session.h"
#include "app/app.h"
#include "games/bowling/session.h"
#include "pico/stdlib.h"
#include "app/input_source.h"

static unsigned slot(AppView view);
bool toss_view(AppView v){return v==BASKETBALL_VIEW||v==CUP_PONG_VIEW;}
bool game_view(AppView v){return v==BOWLING_VIEW||v==BOWLING_TUNING_VIEW||toss_view(v);}
bool game_over(const AppState *s){
    if(s->view==BASKETBALL_VIEW)return s->basketball.over;
    if(s->view==CUP_PONG_VIEW)return s->cup_pong.over;
    return s->view==BOWLING_VIEW&&s->game.over;
}
float game_duration(const AppState *s){return toss_view(s->view)?s->toss.duration:s->path.duration;}
void game_enter(AppView view){
    app.view=view;app.has_shot=false;
    if(view==BASKETBALL_VIEW&&!app.basketball.initialized)toss_game_reset(&app.basketball);
    if(view==CUP_PONG_VIEW&&!app.cup_pong.initialized)toss_game_reset(&app.cup_pong);
    if(view==BOWLING_VIEW&&!app.game.initialized)bowl_game_reset(&app.game);
    app.state=!healthy?SENSOR_ERROR:calibrated?READY:NEED_CAL;
}
void game_reset(void){
    if(app.view==RESULTS_VIEW)app.view=app.selected_game;
    MultiplayerGame *m=&app.multiplayer[slot(app.view)];
    if(m->initialized){unsigned count=m->count;m->initialized=false;app.selected_game=app.view;game_start_players(count);return;}
    if(app.view==BASKETBALL_VIEW)toss_game_reset(&app.basketball);
    else if(app.view==CUP_PONG_VIEW)toss_game_reset(&app.cup_pong);
    else {bowl_game_reset(&app.game);app.view=BOWLING_VIEW;}
    app.has_shot=false;app.state=!healthy?SENSOR_ERROR:calibrated?READY:NEED_CAL;
}
//dispatch to the selected sport, save the score, and mark when its player turn should end.
void game_finish_throw(void){
    if(!game_view(app.view))return;
    if(!toss_view(app.view)){
        unsigned frame=app.game.frame;bowling_finish_throw();
        if(app.view==BOWLING_VIEW){game_store_player();app.turn_pending=app.multiplayer[0].initialized&&(app.game.over||app.game.frame!=frame);}
        return;
    }
    bool basketball=app.view==BASKETBALL_VIEW;
    TossGame *g=basketball?&app.basketball:&app.cup_pong;
    if(!g->initialized)toss_game_reset(g);
    if(g->over){app.has_shot=false;return;}
    toss_simulate(basketball,&app.shot,g->aim_x,g->aim_y,g->cups,&app.toss);
    toss_game_record(g,basketball,&app.toss);
    app.animation_start=time_us_64();app.state=PLAYING;
    game_store_player();app.turn_pending=app.multiplayer[slot(app.view)].initialized;
}

static unsigned slot(AppView view){return view==BASKETBALL_VIEW?1:view==CUP_PONG_VIEW?2:0;}
const MultiplayerGame *game_players(const AppState *s){return &s->multiplayer[slot(s->view==RESULTS_VIEW?s->selected_game:s->view)];}
//copy the active score/rack into that player bank before changing screens or turns.
void game_store_player(void){
    if(app.view==BOWLING_TUNING_VIEW||!game_view(app.view))return;
    MultiplayerGame *m=&app.multiplayer[slot(app.view)];if(!m->initialized)return;
    if(app.view==BOWLING_VIEW)m->bowling[m->current]=app.game;
    else m->toss[m->current]=app.view==BASKETBALL_VIEW?app.basketball:app.cup_pong;
}
//restore the next player score and aim state while clearing the previous throw animation.
static void load_player(void){
    MultiplayerGame *m=&app.multiplayer[slot(app.view)];
    if(app.view==BOWLING_VIEW)app.game=m->bowling[m->current];
    else if(app.view==BASKETBALL_VIEW)app.basketball=m->toss[m->current];
    else app.cup_pong=m->toss[m->current];
    app.has_shot=false;app.turn_pending=false;
    app.state=!healthy?SENSOR_ERROR:calibrated?READY:NEED_CAL;
}
void game_choose_players(AppView view){
    game_store_player();app.selected_game=view;
    MultiplayerGame *m=&app.multiplayer[slot(view)];
    app.player_choice=m->initialized?m->count:1;app.view=PLAYER_SETUP_VIEW;
    app.has_shot=false;app.turn_pending=false;
}
//initialize up to five separate player records, or resume a match with the same player count.
void game_start_players(unsigned count){
    if(count<1||count>MAX_PLAYERS)return;
    app.view=app.selected_game;MultiplayerGame *m=&app.multiplayer[slot(app.view)];
    //re-selecting the same count resumes the saved match. NEWGAME resets it.
    if(!m->initialized||m->count!=count){
        *m=(MultiplayerGame){0};m->count=count;m->initialized=true;
        for(unsigned i=0;i<count;i++){
            if(app.view==BOWLING_VIEW)bowl_game_reset(&m->bowling[i]);else toss_game_reset(&m->toss[i]);
        }
    }
    load_player();
    if(m->finished)app.view=RESULTS_VIEW;
}
//wait for animation completion, skip finished players, and show results when everyone is done.
void game_update_turn(void){
    if(!app.turn_pending||app_playback_active()||!game_view(app.view)||app.view==BOWLING_TUNING_VIEW)return;
    mutex_enter_blocking(&app_lock);
    MultiplayerGame *m=&app.multiplayer[slot(app.view)];game_store_player();
    unsigned next=m->current;bool found=false;
    for(unsigned i=1;i<=m->count;i++){
        unsigned candidate=(m->current+i)%m->count;
        bool over=app.view==BOWLING_VIEW?m->bowling[candidate].over:m->toss[candidate].over;
        if(!over){next=candidate;found=true;break;}
    }
    if(found){m->current=next;load_player();}
    else {m->finished=true;app.turn_pending=false;app.has_shot=false;app.selected_game=app.view;app.view=RESULTS_VIEW;}
    mutex_exit(&app_lock);source_request(OP_STOP);
}

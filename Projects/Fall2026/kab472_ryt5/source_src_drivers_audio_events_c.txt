//translate screen changes and bowling impacts into music, pin-hit, and queued strike playback.
#include "audio.h"
#include "app/app.h"
#include "pico/stdlib.h"
static bool was_home,tracking,hit_played,strike_played;
static bool rim_played,score_played,out_played;
static AppView shot_view;
static uint64_t shot_start,hit_at,strike_at;
static uint64_t pending_strike;
void audio_update(void){
    uint64_t now=time_us_64();
    bool home=app.view==HOME_VIEW;
    //a player's turn can finish before the pin sound finishes. Keep the
    //celebration queued across player changes and the final results screen.
    if(app.view!=BOWLING_VIEW&&app.view!=RESULTS_VIEW)pending_strike=0;
    if(pending_strike&&now>=pending_strike){audio_play(AUDIO_STRIKE);pending_strike=0;}
    if(home!=was_home){audio_play(home?AUDIO_THEME:AUDIO_SILENT);was_home=home;tracking=false;}
    bool basketball=app.view==BASKETBALL_VIEW,toss=basketball||app.view==CUP_PONG_VIEW;
    if(app.view!=BOWLING_VIEW&&!toss){if(tracking&&app.view!=RESULTS_VIEW)audio_play(AUDIO_SILENT);tracking=false;return;}
    if(!app.has_shot){tracking=false;return;}
    if(!tracking||shot_start!=app.animation_start||shot_view!=app.view){
        tracking=true;shot_start=app.animation_start;shot_view=app.view;hit_played=strike_played=false;
        rim_played=score_played=out_played=false;
        if(!toss){
            hit_at=app.path.pin_frames?shot_start+(uint64_t)(app.path.pins[0].t*1000000):UINT64_MAX;
            strike_at=app.path.knocked==10&&hit_at!=UINT64_MAX?hit_at+2671000:UINT64_MAX;
        }
    }
    if(toss){
        float elapsed=now>=shot_start?(now-shot_start)*1e-6f:0;
        const TossPath *p=&app.toss;
        if(basketball&&p->rim&&p->rim_at>=0&&elapsed>=p->rim_at&&!rim_played){
            audio_play(AUDIO_BASKETBALL_RIM);rim_played=true;
        }
        if(p->made&&p->score_at>=0&&elapsed>=p->score_at&&!score_played){
            audio_play(basketball?AUDIO_BASKETBALL_SWISH:AUDIO_CUP_PONG_SUCCESS);score_played=true;
        }
        if(!p->made&&p->out_at>=0&&elapsed>=p->out_at&&!out_played){
            audio_play(AUDIO_YEET);out_played=true;
        }
        return;
    }
    if(tracking&&now>=hit_at&&!hit_played){
        audio_play(AUDIO_PINS);hit_played=true;
        if(strike_at!=UINT64_MAX&&!strike_played){pending_strike=now+2671000;strike_played=true;}
    }
}

#include "app/app.h"
#include "drivers/audio/audio.h"
#include "drivers/audio/codec.h"
AppState app;
static uint64_t clock_us;
static unsigned last_clip,plays;
uint64_t time_us_64(void){return clock_us;}
void audio_play(unsigned clip){last_clip=clip;plays++;}
#include "../src/drivers/audio/events.c"
int test_audio_events(void){
    app=(AppState){0};app.view=HOME_VIEW;clock_us=0;audio_update();
    if(last_clip!=AUDIO_THEME||plays!=1)return 1;
    audio_update();if(plays!=1)return 2;
    app.view=PLAYER_SETUP_VIEW;audio_update();if(last_clip!=AUDIO_SILENT)return 3;
    app.view=BOWLING_VIEW;app.has_shot=true;app.animation_start=100000;
    app.path.pin_frames=1;app.path.pins[0].t=2;app.path.knocked=10;
    clock_us=100000;unsigned before=plays;audio_update();if(plays!=before)return 4;
    clock_us=2099999;audio_update();if(plays!=before)return 5;
    clock_us=2100000;audio_update();if(last_clip!=AUDIO_PINS)return 6;
    before=plays;audio_update();if(plays!=before)return 7;
    // Final results can arrive before the pin-hit clip finishes.
    app.view=RESULTS_VIEW;app.has_shot=false;
    clock_us=3000000;audio_update();
    clock_us=4771000;audio_update();if(last_clip!=AUDIO_STRIKE)return 8;
    app.view=RESULTS_VIEW;audio_update();if(last_clip!=AUDIO_STRIKE)return 12;
    app.view=HOME_VIEW;audio_update();if(last_clip!=AUDIO_THEME)return 9;
    app.view=BOWLING_VIEW;app.has_shot=true;app.animation_start=5000000;app.path.pin_frames=0;app.path.knocked=0;
    clock_us=6000000;audio_update();before=plays;
    clock_us=9000000;audio_update();if(plays!=before)return 10; // gutter is silent
    app.view=BOWLING_TUNING_VIEW;audio_update();before=plays;
    clock_us=12000000;audio_update();if(plays!=before)return 11;
    return 0;
}
void test_decode(const unsigned char *bytes,unsigned count,int16_t *output){
    AudioDecoder decoder={0};for(unsigned i=0;i<count;i++)output[i]=(int16_t)audio_decode(&decoder,i&1?bytes[i/2]>>4:bytes[i/2]&15);
}
int test_toss_audio_events(void){
    app=(AppState){0};app.view=HOME_VIEW;audio_update();
    // A rim contact followed by a made basket uses both clips at their times.
    app.view=BASKETBALL_VIEW;app.has_shot=true;app.animation_start=1000000;
    app.toss=(TossPath){.rim=true,.made=true,.rim_at=.25f,.score_at=.5f,.out_at=.3f};
    clock_us=1000000;audio_update();unsigned before=plays;
    clock_us=1249999;audio_update();if(plays!=before)return 1;
    clock_us=1250000;audio_update();if(last_clip!=AUDIO_BASKETBALL_RIM||plays!=before+1)return 2;
    clock_us=1400000;audio_update();if(plays!=before+1)return 3; // no yeet on a made shot
    clock_us=1500000;audio_update();if(last_clip!=AUDIO_BASKETBALL_SWISH||plays!=before+2)return 4;
    before=plays;clock_us=2000000;audio_update();if(plays!=before)return 5;
    // A returning rim miss stays on the rim sound, never yeet.
    app.animation_start=3000000;app.toss=(TossPath){.rim=true,.rim_at=.5f,.score_at=-1,.out_at=-1};
    clock_us=3000000;audio_update();
    before=plays;clock_us=3250000;audio_update();if(plays!=before)return 6;
    clock_us=3500000;audio_update();if(last_clip!=AUDIO_BASKETBALL_RIM||plays!=before+1)return 7;
    before=plays;clock_us=4000000;audio_update();if(plays!=before)return 8;
    // A clean high overshoot plays yeet once at its qualifying crossing.
    app.animation_start=4100000;app.toss=(TossPath){.rim_at=-1,.score_at=-1,.out_at=.25f};
    clock_us=4100000;audio_update();clock_us=4349999;audio_update();if(plays!=before)return 17;
    clock_us=4350000;audio_update();if(last_clip!=AUDIO_YEET||plays!=before+1)return 18;
    before=plays;clock_us=4500000;audio_update();if(plays!=before)return 19;
    // Ordinary in-bounds misses and cup-rim-only contacts stay silent.
    app.view=CUP_PONG_VIEW;app.animation_start=5000000;
    app.toss=(TossPath){.rim=true,.rim_at=.2f,.score_at=-1,.out_at=-1};
    clock_us=5000000;audio_update();clock_us=5800000;audio_update();if(plays!=before)return 9;
    app.animation_start=6000000;app.toss=(TossPath){.rim_at=-1,.score_at=-1,.out_at=.5f};
    clock_us=6000000;audio_update();clock_us=6500000;audio_update();if(last_clip!=AUDIO_YEET||plays!=before+1)return 10;
    // Cup success, including the final cup in multiplayer, survives the turn change.
    app.animation_start=7000000;app.turn_pending=true;
    app.toss=(TossPath){.made=true,.cup=9,.rim_at=-1,.score_at=.5f,.out_at=-1};
    clock_us=7000000;audio_update();before=plays;
    clock_us=7499999;audio_update();if(plays!=before)return 11;
    clock_us=7500000;audio_update();if(last_clip!=AUDIO_CUP_PONG_SUCCESS||plays!=before+1)return 12;
    app.has_shot=false;audio_update();if(plays!=before+1)return 13;
    app.view=RESULTS_VIEW;audio_update();if(plays!=before+1)return 14;
    app.view=HOME_VIEW;audio_update();if(last_clip!=AUDIO_THEME)return 15;
    app.view=BOWLING_TUNING_VIEW;audio_update();before=plays;
    clock_us=9000000;audio_update();if(plays!=before)return 16;
    return 0;
}

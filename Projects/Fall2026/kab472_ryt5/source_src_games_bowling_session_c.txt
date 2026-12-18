//connect a classified throw to simulation, score recording, and animation start time.
#include "session.h"
#include "app/app.h"
#include "pico/stdlib.h"

//restart playback of the stored trajectory without recording another score.
void bowling_replay(void) {
    app.animation_start=time_us_64();app.state=PLAYING;
}
//recalculate the preview from the current shot and settings, then restart its animation.
void bowling_tuning_simulate(void){
    bowl_simulate(&app.shot,&app.tuning,shot_seed,&app.path);
    bowling_replay();
}
//preserve the pre-roll scorecard, simulate against standing pins, and record the resulting down mask.
void bowling_finish_throw(void){
    if(app.view==BOWLING_TUNING_VIEW){bowling_tuning_simulate();return;}
    if(!app.game.initialized)bowl_game_reset(&app.game);
    app.before_roll=app.game;app.roll_rack=app.game.standing;
    bowl_simulate_rack(&app.shot,&app.tuning,shot_seed,app.roll_rack,&app.path);
    unsigned down=app.path.pin_frames?app.path.pins[app.path.pin_frames-1].down:0;
    bowl_game_record(&app.game,down);
    bowling_replay();
}

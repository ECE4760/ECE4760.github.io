//allocate the shared application state and synchronization objects used by both ground-station cores.
#include "app.h"
#include "pico/stdlib.h"
#include "games/session.h"

AppState app;
mutex_t app_lock;
bool healthy,calibrated;
unsigned shot_seed=1;

bool app_playback_active(void){
    return game_view(app.view)&&app.has_shot&&
        (time_us_64()-app.animation_start)*1e-6f<game_duration(&app);
}

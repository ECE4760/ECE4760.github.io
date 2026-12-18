//application state holds the selected screen, player banks, capture status, and current trajectory.
#ifndef SPORTS_APP_STATE_H
#define SPORTS_APP_STATE_H
#include <stdbool.h>
#include <stdint.h>
#include "games/bowling/bowling.h"
#include "games/toss.h"
#include "common/control.h"

typedef enum {
    HOME_VIEW, BOWLING_VIEW, SETTINGS_VIEW, BASKETBALL_VIEW, CUP_PONG_VIEW, QUIT_VIEW, BOWLING_TUNING_VIEW, PLAYER_SETUP_VIEW, RESULTS_VIEW
} AppView;
#define MAX_PLAYERS 5
typedef struct {
    unsigned count,current;
    bool initialized,finished;
    BowlGame bowling[MAX_PLAYERS];
    TossGame toss[MAX_PLAYERS];
} MultiplayerGame;
typedef struct AppState {
    int state;
    AppView view,return_view;
    unsigned menu_index, settings_index, tuning_index;
    AppView selected_game;
    unsigned player_choice;
    bool turn_pending;
    MultiplayerGame multiplayer[3];
    unsigned countdown,phase,errors,missed,rail,samples;
    bool sensor_ok,is_calibrated,wireless_connected;
    bool has_shot;
    bool collecting,collection_review,collection_saving;
    unsigned collection_counts[5],collection_label,collection_requested,collection_row,collection_raw;
    BowlThrow collection_prediction;
    float target_power,target_hook;
    BowlGame game,before_roll;
    unsigned roll_rack;
    BowlTuning tuning;
    BowlThrow shot;
    TossGame basketball,cup_pong;
    //only the selected game's last throw is displayed. Share trajectory RAM
    //to preserve the single-framebuffer ground station's memory budget.
    union { BowlPath path; TossPath toss; };
    uint64_t animation_start;
} AppState;

#endif

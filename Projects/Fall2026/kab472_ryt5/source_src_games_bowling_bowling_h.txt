//bowling data contracts: motion features, tuning parameters, pin masks, paths, and frame scores.
#ifndef SPORTS_BOWLING_H
#define SPORTS_BOWLING_H
#include <stdbool.h>
#define BOWL_FEATURES 13
#define BOWL_PATH_MAX 1600
//corner pin centers are +/-0.825. Rack spacing 0.55 represents 12 inches.
//ball/pin diameters use USBC 8.5/4.766-inch proportions at that scale.
#define BOWL_HALF_WIDTH 0.98f
#define BOWL_START_LIMIT (BOWL_HALF_WIDTH-BOWL_BALL_RADIUS-0.02f)
#define BOWL_HEAD_PIN_Y 16.2f
#define BOWL_LENGTH 18.0f
#define BOWL_BALL_RADIUS 0.195f
#define BOWL_PIN_RADIUS 0.109f
#define BOWL_PIN_COUNT 10
#define BOWL_PIN_FRAMES 48
#define BOWL_FULL_RACK ((1u << BOWL_PIN_COUNT)-1u)
typedef struct {
    int rolls[10][3], cumulative[10]; //-1 means not rolled / bonus still pending
    unsigned frame, ball, standing, total;
    bool over, initialized;
} BowlGame;
//clear the scorecard and restore all pins; -1 marks rolls or cumulative scores not yet known.
void bowl_game_reset(BowlGame *game);
//accept only currently standing pins, advance the frame, and grant tenth-frame bonus rolls when earned.
bool bowl_game_record(BowlGame *game, unsigned knocked_mask);
typedef struct {
    unsigned count;
    float peak, low[3], high[3], integral[3], sum_a[3], previous_g[3], previous_t;
} BowlFeatures;
typedef struct { int label; float power, hook, certainty, peak, features[13]; } BowlThrow;
typedef struct {
    float start_x, aim_deg, speed_gain, hook_gain, friction, hook_start, randomness;
    //hook_start is distance from release; a 4-unit hook phase precedes straight roll.
} BowlTuning;
typedef struct { float x,y,t; } BowlPoint;
typedef struct {
    float t, x[BOWL_PIN_COUNT], y[BOWL_PIN_COUNT];
    unsigned down;
} BowlPinFrame;
typedef struct {
    BowlPoint points[BOWL_PATH_MAX];
    unsigned count;
    int pin; //first contacted pin, -1 if none
    bool gutter, stopped;
    float speed, hook_accel;
    BowlPinFrame pins[BOWL_PIN_FRAMES];
    unsigned pin_frames, knocked;
    float duration; //includes pin settling after the ball leaves the lane
    unsigned standing; //pins present at the start of this roll
} BowlPath;
extern const char *bowl_labels[5];
//reset accumulators and initialize extrema so the first sample sets valid minimum/maximum values.
void bowl_features_reset(BowlFeatures *f);
//accumulate peak acceleration, gyro extremes, gyro integrals, and average-acceleration sums.
void bowl_features_add(BowlFeatures *f, const float a[3], const float g[3], float t);
//reject short or inactive captures, normalize features, and compare them with trained class centers.
bool bowl_classify(const BowlFeatures *f, BowlThrow *result);
BowlTuning bowl_defaults(void);
//validate named tuning parameters and their allowed ranges before changing the simulation settings.
bool bowl_set(BowlTuning *t, const char *key, float value);
//convert a pin index into triangular rack coordinates shared by physics and drawing.
void bowl_pin(int index, float *x, float *y);
//optional cooperative service hook; must not reenter simulation or mutate game state.
void bowl_set_service_hook(void (*service)(void));
//run a throw against a full rack; scored spare attempts use the remaining-pin variant instead.
void bowl_simulate(const BowlThrow *shot, const BowlTuning *tuning, unsigned seed, BowlPath *path);
//step lane travel at 120 hz and find the earliest pin, gutter, or lane-end crossing in each segment.
void bowl_simulate_rack(const BowlThrow *shot, const BowlTuning *tuning, unsigned seed,
                        unsigned standing, BowlPath *path);
#endif

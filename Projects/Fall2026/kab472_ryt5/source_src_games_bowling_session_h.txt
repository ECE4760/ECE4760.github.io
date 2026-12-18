//bowling actions separate tuning replays from scored throws.
#ifndef SPORTS_BOWLING_SESSION_H
#define SPORTS_BOWLING_SESSION_H

//preserve the pre-roll scorecard, simulate against standing pins, and record the resulting down mask.
void bowling_finish_throw(void);
//recalculate the preview from the current shot and settings, then restart its animation.
void bowling_tuning_simulate(void);
//restart playback of the stored trajectory without recording another score.
void bowling_replay(void);
#endif

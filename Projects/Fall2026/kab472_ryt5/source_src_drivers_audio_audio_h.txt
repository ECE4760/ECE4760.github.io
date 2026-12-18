//audio playback and terminal controls used by the ground-station main loop.
#ifndef SPORTS_AUDIO_H
#define SPORTS_AUDIO_H
#include <stdbool.h>
enum { AUDIO_SILENT,AUDIO_THEME,AUDIO_PINS,AUDIO_STRIKE,
       AUDIO_BASKETBALL_RIM,AUDIO_BASKETBALL_SWISH,AUDIO_CUP_PONG_SUCCESS,AUDIO_YEET };
void audio_init(void);
void audio_play(unsigned clip);
bool audio_command(const char *line);
void audio_update(void);
#endif

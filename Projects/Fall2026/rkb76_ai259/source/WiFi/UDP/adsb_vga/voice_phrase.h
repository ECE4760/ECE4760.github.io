#ifndef VOICE_PHRASE_H
#define VOICE_PHRASE_H
#include "adsb_announcer.h"
#include "voice_assets/voice_clips.h"

#define VOICE_MAX_TOKENS 64
#define VOICE_GAP_SAMPLES (VOICE_SAMPLE_RATE*35u/1000u)
typedef struct { voice_token_t tokens[VOICE_MAX_TOKENS]; unsigned count; } voice_phrase_t;
typedef struct {
    const voice_phrase_t *phrase;
    const uint8_t *samples;
    size_t sample_bytes;
    unsigned token;
    uint32_t offset, gap;
    bool active;
} voice_stream_t;

voice_token_t voice_category_token(unsigned type, unsigned category);
void voice_phrase_build(voice_phrase_t *phrase, const adsb_announcement_t *message);
void voice_stream_start(voice_stream_t *stream, const voice_phrase_t *phrase,
                         const uint8_t *samples, size_t bytes);
/* Signed 12-bit sample centered on zero. */
int16_t voice_stream_next(voice_stream_t *stream);
/* DAC A, unity gain (2.048 V full scale), active, 12-bit sample. */
uint16_t voice_mcp4822_word(int sample, unsigned volume_percent);
#endif

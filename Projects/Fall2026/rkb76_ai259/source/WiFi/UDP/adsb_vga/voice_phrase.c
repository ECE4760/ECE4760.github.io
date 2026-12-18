/*
Aircraft speech clips

Builds announcement phrases and converts recorded samples into DAC words
*/

#include "voice_phrase.h"
#include <stdio.h>
#include <string.h>

// Keep each phrase within the fixed token array
static void append(voice_phrase_t *p, voice_token_t token) {
    if (p->count < VOICE_MAX_TOKENS) p->tokens[p->count++] = token;
}

// Build a spoken number from the recordings for thousands hundreds tens and units
static void number(voice_phrase_t *p, unsigned value) {
    if (value >= 1000) {
        number(p, value/1000);
        append(p, VOICE_THOUSAND);
        value %= 1000;
        if (!value) return;
    }
    if (value >= 100) {
        append(p, (voice_token_t)(VOICE_NUMBER_0+value/100));
        append(p, VOICE_HUNDRED);
        value %= 100;
        if (!value) return;
    }
    if (value < 20) append(p, (voice_token_t)(VOICE_NUMBER_0+value));
    else {
        append(p, (voice_token_t)(VOICE_NUMBER_20+(value/10)-2));
        if (value%10) append(p, (voice_token_t)(VOICE_NUMBER_0+value%10));
    }
}

// Choose a category recording from the ADSB type code and category bits
voice_token_t voice_category_token(unsigned type, unsigned category) {
    static const voice_token_t set_a[] = {VOICE_UNKNOWN, VOICE_LIGHT, VOICE_MEDIUM_ONE,
        VOICE_MEDIUM_TWO, VOICE_HIGH_VORTEX, VOICE_HEAVY, VOICE_HIGH_PERFORMANCE, VOICE_ROTORCRAFT};
    static const voice_token_t set_b[] = {VOICE_UNKNOWN, VOICE_GLIDER, VOICE_LIGHTER_THAN_AIR,
        VOICE_PARACHUTIST, VOICE_ULTRALIGHT, VOICE_UNKNOWN, VOICE_UNMANNED, VOICE_SPACE_VEHICLE};
    static const voice_token_t set_c[] = {VOICE_UNKNOWN, VOICE_SURFACE_EMERGENCY,
        VOICE_SURFACE_SERVICE, VOICE_GROUND_OBSTRUCTION};
    if (type == 4 && category < 8) return set_a[category];
    if (type == 3 && category < 8) return set_b[category];
    if (type == 2 && category < 4) return set_c[category];
    return VOICE_UNKNOWN;
}

// Build a list of clip IDs for the aircraft identity category and altitude
void voice_phrase_build(voice_phrase_t *p, const adsb_announcement_t *m) {
    memset(p, 0, sizeof(*p));
    append(p, VOICE_NOW_TRACKING);
    // Use the callsign when available or spell the six digit ICAO address
    char identity[9];
    if (m->callsign[0]) {
        append(p, VOICE_CALLSIGN);
        memcpy(identity, m->callsign, 8);
        identity[8] = 0;
    } else {
        append(p, VOICE_ICAO);
        snprintf(identity, sizeof(identity), "%06lX", (unsigned long)(m->icao & 0xffffffu));
    }
    // The letter clips use the phonetic alphabet and the digits are spoken individually
    for (const char *c = identity; *c; ++c) {
        if (*c >= 'A' && *c <= 'Z') append(p, (voice_token_t)(VOICE_LETTER_A+*c-'A'));
        else if (*c >= '0' && *c <= '9') append(p, (voice_token_t)(VOICE_NUMBER_0+*c-'0'));
    }
    append(p, m->category_type == 4 ? VOICE_WAKE_CATEGORY : VOICE_CATEGORY);
    append(p, voice_category_token(m->category_type, m->category));
    // Speak altitude in feet when available and handle below sea level readings
    if (m->altitude_valid && m->altitude_ft >= -10000 && m->altitude_ft <= 200000) {
        append(p, VOICE_AT_ALTITUDE);
        int altitude = m->altitude_ft;
        if (altitude < 0) { append(p, VOICE_MINUS); altitude = -altitude; }
        number(p, (unsigned)altitude);
        append(p, VOICE_FEET);
    } else append(p, VOICE_ALTITUDE_UNKNOWN);
}

// Start the cursor at the first clip and retain the bounds of the flash sample bank
void voice_stream_start(voice_stream_t *s, const voice_phrase_t *phrase,
                         const uint8_t *samples, size_t bytes) {
    *s = (voice_stream_t){.phrase=phrase, .samples=samples, .sample_bytes=bytes,
                          .active=phrase->count > 0 && samples != NULL};
}

// Return one sample per tick and insert a short gap between recorded clips
int16_t voice_stream_next(voice_stream_t *s) {
    if (!s->active) return 0;
    if (s->gap) { --s->gap; return 0; }
    if (s->token >= s->phrase->count) { s->active = false; return 0; }
    voice_token_t token = s->phrase->tokens[s->token];
    if ((unsigned)token >= VOICE_CLIP_COUNT) { s->active = false; return 0; }
    // Check the generated clip offset and length before reading flash
    const voice_clip_t *clip = &voice_clips[token];
    if (clip->offset > s->sample_bytes || clip->length > s->sample_bytes-clip->offset || !clip->length) {
        s->active = false;
        return 0;
    }
    // Convert the unsigned eight bit sample to a signed value centered on zero
    int16_t sample = (int16_t)(((int)s->samples[clip->offset+s->offset]-128)*16);
    if (++s->offset >= clip->length) {
        s->offset = 0;
        if (++s->token < s->phrase->count) s->gap = VOICE_GAP_SAMPLES;
        else s->active = false;
    }
    return sample;
}

// Apply volume and add the DAC midpoint then select active channel A at unity gain
uint16_t voice_mcp4822_word(int sample, unsigned volume_percent) {
    if (volume_percent > 100) volume_percent = 100;
    if (sample < -2048) sample = -2048;
    if (sample > 2047) sample = 2047;
    int value = 2048+sample*(int)volume_percent/100;
    return (uint16_t)(0x3000u | (unsigned)value);
}

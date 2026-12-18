#ifndef ADSB_VOICE_H
#define ADSB_VOICE_H
#include "adsb_announcer.h"

typedef struct {
    bool ready, failed, enabled, busy;
    unsigned volume, queued;
    uint32_t spoken, cancelled, suppressed, queue_full;
} adsb_voice_status_t;

/* Owns SPI1 and core 1. GP12=manual CS, GP14=SCK, GP15=SDI. Ground LDAC. */
void adsb_voice_init(void);
bool adsb_voice_enqueue(const adsb_announcement_t *announcement);
bool adsb_voice_test(void);
bool adsb_voice_tone(void);
void adsb_voice_set_enabled(bool enabled);
void adsb_voice_set_volume(unsigned percent);
void adsb_voice_cancel(void);
adsb_voice_status_t adsb_voice_status(void);
#endif

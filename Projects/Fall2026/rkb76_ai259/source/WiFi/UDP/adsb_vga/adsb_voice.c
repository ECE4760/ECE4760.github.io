/*
Aircraft audio output

Runs recorded speech and a test tone through the SPI DAC on core 1
*/

#include "adsb_voice.h"
#include "voice_phrase.h"
#include "vga16_graphics_v3.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/util/queue.h"
#include "hardware/spi.h"
#include "hardware/sync.h"
#include <stdatomic.h>

// Drive chip select in software because the DAC only receives data
#define DAC_CS 1
#define DAC_SCK 2
#define DAC_SDI 3
#define AUDIO_QUEUE_SIZE 16

_Static_assert(DAC_CS < HSYNC || DAC_CS > RED_PIN, "DAC CS overlaps VGA");
_Static_assert(DAC_SCK < HSYNC || DAC_SCK > RED_PIN, "DAC SCK overlaps VGA");
_Static_assert(DAC_SDI < HSYNC || DAC_SDI > RED_PIN, "DAC SDI overlaps VGA");

// The generated assembly file places the recorded samples in flash
extern const uint8_t voice_samples[], voice_samples_end[];
// Each queued job keeps a copy of the announcement and the playback generation
typedef struct {
    adsb_announcement_t announcement;
    uint32_t epoch;
    bool tone;
} voice_job_t;

// The queue and atomic controls are shared by the main loop and the audio core
static queue_t jobs;
static atomic_bool ready, failed, enabled = true, busy;
static atomic_uint volume = 25, epoch, spoken, cancelled, suppressed, queue_full;
// Core 1 and its sample interrupt own the current phrase and sample position
static voice_phrase_t phrase;
static voice_stream_t stream;
static bool tone_active;
static uint32_t tone_phase, tone_remaining, playback_epoch;
static repeating_timer_t sample_timer;

// Clock one sixteen bit word into the DAC and latch it when chip select rises
static inline void dac_write(uint16_t word) {
    gpio_put(DAC_CS, 0);
    spi_write16_blocking(spi0, &word, 1);
    gpio_put(DAC_CS, 1);
}

// Write one sample every 125 microseconds and leave decoding and drawing to core 0
static bool sample_tick(repeating_timer_t *timer) {
    (void)timer;
    if (!atomic_load_explicit(&busy, memory_order_relaxed)) return true;
    // Return the DAC to its midpoint when playback is muted or the track data was reset
    if (!atomic_load_explicit(&enabled, memory_order_relaxed) ||
        playback_epoch != atomic_load_explicit(&epoch, memory_order_relaxed)) {
        dac_write(voice_mcp4822_word(0, 0));
        atomic_fetch_add_explicit(&cancelled, 1, memory_order_relaxed);
        atomic_store_explicit(&busy, false, memory_order_release);
        return true;
    }
    int sample;
    bool finished;
    if (tone_active) {
        // Generate one second of a 440 Hz triangle wave with a short ramp at each end
        tone_phase += (uint32_t)(440ull*4294967296ull/VOICE_SAMPLE_RATE);
        unsigned p = tone_phase >> 20;
        sample = p < 2048 ? (int)p*2-2048 : 6143-(int)p*2;
        unsigned ramp = VOICE_SAMPLE_RATE/100;
        unsigned elapsed = VOICE_SAMPLE_RATE-tone_remaining;
        if (elapsed < ramp) sample = sample*(int)elapsed/(int)ramp;
        else if (tone_remaining < ramp) sample = sample*(int)tone_remaining/(int)ramp;
        finished = --tone_remaining == 0;
    } else {
        sample = voice_stream_next(&stream);
        finished = !stream.active;
    }
    // Read the volume on every tick so it can be adjusted during playback
    dac_write(voice_mcp4822_word(sample, atomic_load_explicit(&volume, memory_order_relaxed)));
    // Return to the midpoint and release the player for the next queue entry
    if (finished) {
        dac_write(voice_mcp4822_word(0, 0));
        if (!tone_active) atomic_fetch_add_explicit(&spoken, 1, memory_order_relaxed);
        atomic_store_explicit(&busy, false, memory_order_release);
    }
    return true;
}

static void audio_core(void) {
    // Create the alarm pool on core 1 so the sample interrupt also runs on core 1
    alarm_pool_t *pool = alarm_pool_create_with_unused_hardware_alarm(1);
    if (!pool || !alarm_pool_add_repeating_timer_us(pool, -125, sample_tick, NULL, &sample_timer)) {
        atomic_store_explicit(&failed, true, memory_order_release);
        for (;;) __wfi();
    }
    atomic_store_explicit(&ready, true, memory_order_release);
    // Take the next job only after the interrupt has finished with the current phrase
    for (;;) {
        if (!atomic_load_explicit(&busy, memory_order_acquire)) {
            voice_job_t job;
            if (queue_try_remove(&jobs, &job)) {
                // Discard jobs left over from before a mute or tracker reset
                if (job.epoch != atomic_load_explicit(&epoch, memory_order_acquire) ||
                    !atomic_load_explicit(&enabled, memory_order_acquire)) {
                    atomic_fetch_add_explicit(&cancelled, 1, memory_order_relaxed);
                    continue;
                }
                voice_phrase_build(&phrase, &job.announcement);
                // Pause interrupts while setting up the new phrase so the timer sees a complete state
                uint32_t interrupts = save_and_disable_interrupts();
                playback_epoch = job.epoch;
                tone_active = job.tone;
                tone_phase = 0;
                tone_remaining = VOICE_SAMPLE_RATE;
                voice_stream_start(&stream, &phrase, voice_samples, (size_t)(voice_samples_end-voice_samples));
                atomic_store_explicit(&busy, true, memory_order_release);
                restore_interrupts(interrupts);
            }
        }
        __wfi();
    }
}

// Configure SPI0 and the DAC before starting the audio core
void adsb_voice_init(void) {
    queue_init(&jobs, sizeof(voice_job_t), AUDIO_QUEUE_SIZE);
    gpio_init(DAC_CS);
    gpio_set_dir(DAC_CS, GPIO_OUT);
    gpio_put(DAC_CS, 1);
    spi_init(spi0, 10000000);
    spi_set_format(spi0, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(DAC_SCK, GPIO_FUNC_SPI);
    gpio_set_function(DAC_SDI, GPIO_FUNC_SPI);
    // Put unused channel B in shutdown
    dac_write(0xa000u);
    // Idle channel A at the middle of its output range
    dac_write(voice_mcp4822_word(0, 0));
    multicore_launch_core1(audio_core);
}

// Return false when the caller should retry a job rather than mark its aircraft announced
static bool enqueue(voice_job_t *job) {
    if (!atomic_load_explicit(&enabled, memory_order_acquire)) {
        atomic_fetch_add_explicit(&suppressed, 1, memory_order_relaxed);
        // Count a muted discovery as handled so it is not announced when sound returns
        return true;
    }
    if (atomic_load_explicit(&failed, memory_order_acquire)) return false;
    job->epoch = atomic_load_explicit(&epoch, memory_order_acquire);
    if (!queue_try_add(&jobs, job)) {
        atomic_fetch_add_explicit(&queue_full, 1, memory_order_relaxed);
        return false;
    }
    return true;
}

// Snapshot the track data so eviction or a position update cannot change a queued phrase
bool adsb_voice_enqueue(const adsb_announcement_t *announcement) {
    voice_job_t job = {.announcement=*announcement};
    return enqueue(&job);
}

// Play a known phrase to check the speech path without receiving aircraft
bool adsb_voice_test(void) {
    adsb_announcement_t test = {.icao=0xabcdef, .callsign="TEST123", .category_type=4,
        .category=1, .altitude_ft=12000, .altitude_valid=true};
    return adsb_voice_enqueue(&test);
}

// Queue a test tone to check the timer and DAC without reading the speech bank
bool adsb_voice_tone(void) {
    voice_job_t test = {.tone=true};
    return enqueue(&test);
}

// Advance the generation so both active playback and queued jobs can detect cancellation
void adsb_voice_cancel(void) { atomic_fetch_add_explicit(&epoch, 1, memory_order_acq_rel); }

void adsb_voice_set_enabled(bool value) {
    atomic_store_explicit(&enabled, value, memory_order_release);
    if (!value) adsb_voice_cancel();
}

void adsb_voice_set_volume(unsigned value) {
    atomic_store_explicit(&volume, value > 100 ? 100 : value, memory_order_release);
}

// Read the player state and counters for the serial and display code
adsb_voice_status_t adsb_voice_status(void) {
    return (adsb_voice_status_t){
        .ready=atomic_load(&ready), .failed=atomic_load(&failed), .enabled=atomic_load(&enabled),
        .busy=atomic_load(&busy), .volume=atomic_load(&volume), .queued=queue_get_level(&jobs),
        .spoken=atomic_load(&spoken), .cancelled=atomic_load(&cancelled),
        .suppressed=atomic_load(&suppressed), .queue_full=atomic_load(&queue_full)
    };
}

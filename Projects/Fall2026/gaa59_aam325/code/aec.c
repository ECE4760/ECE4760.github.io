#include "aec.h"
#include "pico.h"
#include <stdint.h>
#include <string.h>

#define TAPS      256
#define FRAME     128
#define GAIN_STEP (1.0f / 64.0f)

static float history[2 * TAPS];
static float active[TAPS];
static float candidate[TAPS];
static float frame_estimate[FRAME];

static unsigned head;
static unsigned history_filled;
static float previous_far_peak;
static float correction_gain;
static float suppress_gain;
static unsigned hold_frames;
static unsigned better_frames;
static unsigned worse_frames;

// Per-frame telemetry read by Core 0 after Core 1 finishes a job.
uint32_t bench_train;
uint32_t bench_hold;
uint32_t bench_trip;
float bench_gain;

// Counters owned by Core 1; Core 0 reads snapshots via aec_job.
static uint32_t fallback_frames;
static uint32_t history_resets;
static uint32_t promotions;

static inline float magnitude(float x) {
    return x < 0.0f ? -x : x;
}

static inline int16_t pcm16(float x) {
    if (x >= 32767.0f) return 32767;
    if (x <= -32768.0f) return -32768;
    return (int16_t)(x >= 0.0f ? x + 0.5f : x - 0.5f);
}

static inline void clear_history(void) {
    memset(history, 0, sizeof(history));
    head = 0;
    history_filled = 0;
    previous_far_peak = 0.0f;
    correction_gain = 0.0f;
    hold_frames = 0;
    better_frames = 0;
    worse_frames = 0;
    suppress_gain = 1.0f;

    bench_train = 0;
    bench_hold = 0;
    bench_trip = 0;
    bench_gain = 1.0f;
}

void aec_init(void) {
    memset(active, 0, sizeof(active));
    memset(candidate, 0, sizeof(candidate));
    clear_history();

    fallback_frames = 0;
    history_resets = 0;
    promotions = 0;
}

void __not_in_flash_func(aec_reset_history)(void) {
    clear_history();
    history_resets++;
}

void __not_in_flash_func(aec_get_counts)(uint32_t *fallback,
                                          uint32_t *resets,
                                          uint32_t *promoted) {
    *fallback = fallback_frames;
    *resets = history_resets;
    *promoted = promotions;
}

void __not_in_flash_func(aec_process)(const int16_t *far_end,
                                      const int16_t *near_end,
                                      int16_t *out, int n) {
    for (int base = 0; base < n; base += FRAME) {
        int count = n - base;
        if (count > FRAME) count = FRAME;

        bench_train = 0;
        bench_hold = 0;
        bench_trip = 0;
        bench_gain = 1.0f;

        float far_peak = 0.0f;
        float mic_peak = 0.0f;
        for (int i = 0; i < count; i++) {
            float f = magnitude((float)far_end[base + i]);
            float m = magnitude((float)near_end[base + i]);
            if (f > far_peak) far_peak = f;
            if (m > mic_peak) mic_peak = m;
        }

        // Refill the delay line after a discontinuity before filtering.
        if (history_filled < TAPS) {
            for (int i = 0; i < count; i++) {
                float sample = (float)far_end[base + i];
                head = (head - 1u) & (TAPS - 1u);
                history[head] = sample;
                history[head + TAPS] = sample;
            }

            history_filled += (unsigned)count;
            if (history_filled > TAPS) history_filled = TAPS;

            previous_far_peak = far_peak;
            better_frames = 0;
            worse_frames = 0;

            memcpy(out + base, near_end + base, (size_t)count * sizeof(*out));
            continue;
        }

        float ref_peak = far_peak > previous_far_peak
                       ? far_peak : previous_far_peak;
        previous_far_peak = far_peak;

        // Hold adaptation during double-talk or near-clipping mic input.
        if ((ref_peak > 300.0f && mic_peak > 1.5f * ref_peak + 256.0f) ||
            mic_peak >= 32000.0f) {
            hold_frames = 15;
            bench_trip = 1;
        }

        int train = hold_frames == 0 && ref_peak > 300.0f;
        bench_train = train;
        bench_hold = hold_frames != 0;
        if (hold_frames) hold_frames--;

        float power = 0.0f;
        for (int k = 0; k < TAPS; k++) {
            float v = history[head + k];
            power += v * v;
        }

        float active_energy = 0.0f;
        float candidate_energy = 0.0f;
        float mic_energy = 0.0f;

        for (int i = 0; i < count; i++) {
            float sample = (float)far_end[base + i];
            float mic = (float)near_end[base + i];

            head = (head - 1u) & (TAPS - 1u);
            float old = history[head];
            history[head] = sample;
            history[head + TAPS] = sample;

            power += sample * sample - old * old;
            if (power < 0.0f) power = 0.0f;

            const float *x = &history[head];
            float estimate = 0.0f;
            for (int k = 0; k < TAPS; k++) {
                estimate += active[k] * x[k];
            }

            frame_estimate[i] = estimate;
            float residual = mic - estimate;
            mic_energy += mic * mic;
            active_energy += residual * residual;

            // Update candidate (shadow) filter with leaky NLMS.
            if (train) {
                float trial = 0.0f;
                for (int k = 0; k < TAPS; k++) {
                    trial += candidate[k] * x[k];
                }

                float err = mic - trial;
                candidate_energy += err * err;
                float step = 0.10f * err / (power + 4194304.0f);

                for (int k = 0; k < TAPS; k++) {
                    candidate[k] = 0.99999f * candidate[k] + step * x[k];
                }
            }
        }

        // Fall back toward raw mic if active filter increases energy.
        float floor_energy = (float)count * 32.0f * 32.0f;
        int fallback = active_energy > 1.5f * mic_energy + floor_energy;
        if (fallback) fallback_frames++;

        // Residual echo suppression based on fraction of mic energy removed.
        float suppress_target = 1.0f;
        if (train && !fallback && mic_energy > (float)count * 48.0f * 48.0f) {
            float removed_fraction = 1.0f - active_energy / (mic_energy + 1.0f);
            float confidence = (removed_fraction - 0.20f) / 0.55f;
            if (confidence < 0.0f) confidence = 0.0f;
            if (confidence > 1.0f) confidence = 1.0f;
            suppress_target = 1.0f - 0.80f * confidence;
        }

        // Ramp gains across the frame to avoid boundary clicks.
        float suppress_step = (suppress_target - suppress_gain) / (float)count;
        float target_gain = fallback ? 0.0f : 1.0f;

        for (int i = 0; i < count; i++) {
            if (correction_gain < target_gain) {
                correction_gain += GAIN_STEP;
            } else if (correction_gain > target_gain) {
                correction_gain -= GAIN_STEP;
            }

            float residual = (float)near_end[base + i]
                           - correction_gain * frame_estimate[i];
            suppress_gain += suppress_step;
            out[base + i] = pcm16(suppress_gain * residual);
        }

        suppress_gain = suppress_target;
        bench_gain = suppress_target;

        if (!train) {
            better_frames = 0;
            worse_frames = 0;
            continue;
        }

        // Promote candidate after 3 consecutive wins; reset after 3 losses.
        float promotion_floor = (float)count * 12.0f * 12.0f;
        if (candidate_energy + promotion_floor < 0.92f * active_energy) {
            better_frames++;
        } else {
            better_frames = 0;
        }

        if (candidate_energy > 2.0f * active_energy + floor_energy) {
            worse_frames++;
        } else {
            worse_frames = 0;
        }

        if (better_frames >= 3) {
            memcpy(active, candidate, sizeof(active));
            better_frames = 0;
            promotions++;
        } else if (worse_frames >= 3) {
            memcpy(candidate, active, sizeof(candidate));
            worse_frames = 0;
        }
    }
}
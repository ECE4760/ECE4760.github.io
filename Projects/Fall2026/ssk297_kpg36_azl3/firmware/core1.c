#include "core1.h"

#include <stdatomic.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/time.h"
#include "pico/util/queue.h"

#include "predictive.h"

// Core 0 queues state transitions and sensor samples in FIFO order. Core 1
// owns the predictor and publishes calibration status and scores through atomics.
enum {
    INPUT_CAPACITY = 128,
    // State numbers come from the Core 0 state machine in test_sensors.c.
    STATE_UNCALIBRATED = 0,
    STATE_CALIBRATION = 2,
    STATE_READY = 3,
    STATE_EXERCISE = 4,
    STATE_LAST = 5,
    NO_SCORE = 0xff,
};

enum event_kind { STATE, EMG, IMU, PPG };

typedef struct {
    enum event_kind kind;
    // Keep the low 32 bits of the acquisition or state-transition timestamp.
    uint32_t time_us;
    union {
        struct { unsigned int state; uint32_t generation; } phase;
        uint16_t raw_emg;
        int32_t imu[6];
        uint32_t ppg[2];
    } data;
} event_t;

static queue_t inputs;
// These fields are used only by the Core 0 foreground.
static bool started;
static unsigned int core0_state;
static uint32_t core0_generation;

static _Atomic bool calibrated;
static _Atomic uint32_t latest = NO_SCORE;
static _Atomic uint32_t latest_time_us;

static void publish_score(uint32_t generation, uint32_t time_us, int score)
{
    // Pack the 24-bit state generation and 8-bit score into one atomic word,
    // using NO_SCORE when the predictor has no valid score.
    // The release store publishes the preceding timestamp write to Core 0.
    unsigned int code = score < 0 ? NO_SCORE : (unsigned int)score;
    atomic_store_explicit(&latest_time_us, time_us, memory_order_relaxed);
    atomic_store_explicit(&latest, (generation << 8) | code, memory_order_release);
}

static void core1_main(void)
{
    fatigue_init();
    unsigned int state = STATE_UNCALIBRATED;
    uint32_t generation = 0, phase_start = 0, next_update = 0;
    bool resting = false;
    for (;;) {
        event_t event;
        queue_remove_blocking(&inputs, &event);
        const uint32_t now = event.time_us;
        if (event.kind == STATE) {
            const unsigned int next_state = event.data.phase.state;
            // Once rest has ended, phase_start marks the start of the hold.
            // Fit on the transition to ready using the elapsed hold time.
            if (state == STATE_CALIBRATION && next_state == STATE_READY && !resting &&
                fatigue_finish_calibration(now - phase_start)) {
                atomic_store_explicit(&calibrated, true, memory_order_release);
            }
            state = next_state;
            generation = event.data.phase.generation;
            phase_start = now;
            next_update = phase_start + FATIGUE_UPDATE_US;
            resting = state == STATE_CALIBRATION;
            if (resting) {
                fatigue_begin_rest();
            } else if (state == STATE_EXERCISE) {
                fatigue_begin_hold(false);
            } else if (state == STATE_UNCALIBRATED) {
                atomic_store_explicit(&calibrated, false, memory_order_release);
            }
            continue;
        }
        // Accept samples only in active phases. Signed timestamp differences
        // also catch buffered samples from before the phase across timer wrap.
        if ((state != STATE_CALIBRATION && state != STATE_EXERCISE) ||
            (int32_t)(now - phase_start) < 0) {
            continue;
        }

        // Anchor hold timing to the scheduled end of the palm-up rest,
        // even if the next sample is timestamped later.
        if (resting && now - phase_start >= CORE1_CALIBRATION_REST_US) {
            phase_start += CORE1_CALIBRATION_REST_US;
            next_update = phase_start + FATIGUE_UPDATE_US;
            resting = false;
            fatigue_begin_hold(true);
        }

        // During rest, only IMU data feeds the resting orientation estimate.
        switch (event.kind) {
        case EMG:
            if (!resting) {
                fatigue_add_emg(now, event.data.raw_emg);
            }
            break;
        case IMU: {
            // The logger stores accelerometer axes first, then gyroscope axes,
            // in signed fixed-point format with 16 fractional bits.
            float accel[3], gyro[3];
            for (unsigned int axis = 0; axis < 3; ++axis) {
                accel[axis] = event.data.imu[axis] / 65536.0f;
                gyro[axis] = event.data.imu[axis + 3] / 65536.0f;
            }
            fatigue_add_imu(now, accel, gyro);
            // Evaluate after adding the latest IMU sample. If updates were
            // missed, advance to the next scheduled deadline in one step.
            if ((int32_t)(now - next_update) >= 0) {
                uint32_t skipped = (now - next_update) / FATIGUE_UPDATE_US;
                next_update += (skipped + 1) * FATIGUE_UPDATE_US;
                if (state == STATE_CALIBRATION) {
                    // Accumulate the rest baseline or save a hold window for fitting.
                    fatigue_update(now, now - phase_start);
                } else if (atomic_load_explicit(&calibrated, memory_order_relaxed)) {
                    int score = fatigue_update(now, now - phase_start);
#if FATIGUE_ENABLE_PPG
                    // The PPG model falls back to the EMG/IMU score when needed.
                    score = fatigue_ppg_score();
#endif
                    publish_score(generation, now, score);
                }
            }
            break;
        }
        case PPG:
#if FATIGUE_ENABLE_PPG
            if (!resting) {
                fatigue_add_ppg(now, event.data.ppg[0], event.data.ppg[1]);
            }
#endif
            break;
        case STATE:
            break;
        }
    }
}

bool core1_start(void)
{
    if (!started) {
        if (!queue_init(&inputs, sizeof(event_t), INPUT_CAPACITY)) {
            return false;
        }
        multicore_launch_core1(core1_main);
        started = true;
    }
    return true;
}

bool core1_set_state(unsigned int state, uint64_t time_us)
{
    if (!started || state > STATE_LAST) {
        return false;
    }
    if (state != core0_state) {
        // Tag scores by state transition so an earlier hold's score expires
        // as soon as Core 0 changes state, even while Core 1 catches up.
        core0_generation = (core0_generation + 1) & 0xffffffu;
        core0_state = state;
        event_t event = {.kind = STATE, .time_us = (uint32_t)time_us,
                         .data.phase = {state, core0_generation}};
        // State changes are infrequent and must stay ordered with sensor data.
        queue_add_blocking(&inputs, &event);
    }
    return true;
}

bool core1_submit_frame(uint8_t type, uint64_t time_us, const void *payload, size_t payload_size)
{
    if (!started || (core0_state != STATE_CALIBRATION && core0_state != STATE_EXERCISE) || !payload) {
        return false;
    }

    event_t event = {.time_us = (uint32_t)time_us};
    if (type == 'E' && payload_size == sizeof(uint32_t)) {
        uint32_t packed;
        memcpy(&packed, payload, sizeof(packed));
        event.kind = EMG;
        // The raw ADC reading occupies the low 12 bits of the logger word.
        event.data.raw_emg = packed & 0x0fffu;
    } else if (type == 'I' && payload_size == sizeof(event.data.imu)) {
        event.kind = IMU;
        memcpy(event.data.imu, payload, sizeof(event.data.imu));
#if FATIGUE_ENABLE_PPG
    } else if (type == 'P' && payload_size == sizeof(event.data.ppg)) {
        event.kind = PPG;
        memcpy(event.data.ppg, payload, sizeof(event.data.ppg));
#endif
    } else {
        return false;
    }
    // Keep the sampling and logging path moving when the queue fills.
    return queue_try_add(&inputs, &event);
}

bool core1_is_calibrated(void)
{
    return core0_state != STATE_UNCALIBRATED &&
           atomic_load_explicit(&calibrated, memory_order_acquire);
}

bool core1_read_fatigue(uint8_t *score)
{
    if (core0_state != STATE_EXERCISE || !score) {
        return false;
    }
    uint32_t result = atomic_load_explicit(&latest, memory_order_acquire);
    uint32_t code = result & 0xffu;
    uint32_t sample_time = atomic_load_explicit(&latest_time_us, memory_order_relaxed);
    // Require a valid score from this exercise that is less than two updates old.
    if ((result >> 8) != core0_generation || code > 100 ||
        time_us_32() - sample_time >= 2 * FATIGUE_UPDATE_US) {
        return false;
    }
    *score = (uint8_t)code;
    return true;
}

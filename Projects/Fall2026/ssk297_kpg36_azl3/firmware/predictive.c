#include "predictive.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

// Estimate fatigue during a sustained hold by combining elapsed time with
// sensor features. Calibration provides pose references and trains the model
// to estimate hold progress from those features.
enum {
    // Two EMG features, three IMU band-power features, and loss of lift.
    SENSOR_FEATURES = 6,
    BASE_FEATURES = SENSOR_FEATURES * (1 + 2 * FATIGUE_ENABLE_TRENDS),
    FEATURES = BASE_FEATURES + 2 * FATIGUE_ENABLE_PPG,
    HIDDEN = 6,
    TRAIN_WINDOWS = FATIGUE_ENABLE_TRENDS ? 128 : 192,
    TRAIN_EPOCHS = 80,
    MIN_TRAIN_WINDOWS = 12,
    REFERENCE_WINDOWS = 4,
    REFERENCE_LIMIT_US = 12000000,
};

#if FATIGUE_ENABLE_PPG
enum { PPG_DECIMATION = 4, PPG_SAMPLES = FATIGUE_IMU_SAMPLES };
#endif

enum phase { IDLE, REST, CALIBRATION_HOLD, EXERCISE_HOLD };

typedef struct {
    unsigned int next, count;
    uint32_t last_us;
} ring_t;

typedef struct {
    float values[FEATURES];
    uint32_t elapsed_us;
    bool have_ppg;
} observation_t;

typedef struct {
    float center[FEATURES], scale[FEATURES];
    float weight[HIDDEN][FEATURES], bias[HIDDEN];
    float output[HIDDEN], intercept;
    float rest[3], lift[3];
#if FATIGUE_ENABLE_TRENDS
    float early_sensor[SENSOR_FEATURES];
#endif
    float duration_us;
} model_t;

typedef struct {
    float smoothed;
    bool have_score;
} score_filter_t;

#if FATIGUE_ENABLE_TRENDS
typedef struct {
    float reference[SENSOR_FEATURES], recent[SENSOR_FEATURES], slow[SENSOR_FEATURES];
    unsigned int reference_count;
    uint32_t last_us;
    bool initialized;
} hold_features_t;
#endif

static struct {
    enum phase phase;
    ring_t emg_ring, imu_ring;
    uint16_t emg[FATIGUE_EMG_SAMPLES];
    float axes[6][FATIGUE_IMU_SAMPLES];
    float emg_hann[FATIGUE_EMG_SAMPLES], imu_hann[FATIGUE_IMU_SAMPLES];
    float cosine[FATIGUE_EMG_SAMPLES / 2], sine[FATIGUE_EMG_SAMPLES / 2];
    float real[FATIGUE_EMG_SAMPLES], imag[FATIGUE_EMG_SAMPLES];
    uint8_t emg_bins[FATIGUE_EMG_SAMPLES / 2];
    observation_t training[TRAIN_WINDOWS];
    unsigned int training_count, stride, candidates;
    float rest_sum[3], lift[3], rest[3];
    unsigned int rest_count, lift_count;
    model_t model;
#if FATIGUE_ENABLE_TRENDS
    hold_features_t hold;
#endif
    score_filter_t base_filter;
#if FATIGUE_ENABLE_PPG
    ring_t ppg_ring;
    uint32_t ppg[2][PPG_SAMPLES];
    uint32_t ppg_sum[2], ppg_last_us;
    unsigned int ppg_partial, ppg_training_windows;
    model_t optical_model;
    score_filter_t optical_filter;
    int optical_score;
    bool used_ppg;
#endif
} predictor;

static float clamp(float value, float low, float high)
{
    return fminf(high, fmaxf(value, low));
}

static float dot3(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void fatigue_init(void)
{
    const float tau = 6.28318530718f;
    memset(&predictor, 0, sizeof(predictor));
    // Precompute the window weights and FFT rotation factors used by each update.
    for (unsigned int i = 0; i < FATIGUE_EMG_SAMPLES; ++i) {
        predictor.emg_hann[i] = 0.5f - 0.5f * cosf(tau * i / FATIGUE_EMG_SAMPLES);
    }
    for (unsigned int i = 0; i < FATIGUE_IMU_SAMPLES; ++i) {
        predictor.imu_hann[i] = 0.5f - 0.5f * cosf(tau * i / FATIGUE_IMU_SAMPLES);
    }
    for (unsigned int k = 0; k < FATIGUE_EMG_SAMPLES / 2; ++k) {
        predictor.cosine[k] = cosf(tau * k / FATIGUE_EMG_SAMPLES);
        predictor.sine[k] = -sinf(tau * k / FATIGUE_EMG_SAMPLES);
        float hz = k * (1000000.0f / (FATIGUE_EMG_PERIOD_US * FATIGUE_EMG_SAMPLES));
        if (hz >= 20.0f && hz <= 400.0f) {
            // Track interference separately from the usable EMG band.
            // The recordings also contain stationary peaks near 100 Hz multiples.
            bool interference = fabsf(remainderf(hz, 60.0f)) <= 2.0f ||
                                fabsf(remainderf(hz, 100.0f)) <= 1.5f;
            predictor.emg_bins[k] = interference ? 1 : 2;
        }
    }
}

static void reset_windows(void)
{
    // A new phase starts with fresh sample windows, trends, and score filters.
    predictor.emg_ring = (ring_t){0};
    predictor.imu_ring = (ring_t){0};
#if FATIGUE_ENABLE_TRENDS
    predictor.hold = (hold_features_t){0};
#endif
    predictor.base_filter = (score_filter_t){0};
#if FATIGUE_ENABLE_PPG
    predictor.ppg_ring = (ring_t){0};
    predictor.ppg_partial = 0;
    predictor.optical_filter = (score_filter_t){0};
    predictor.optical_score = FATIGUE_UNAVAILABLE;
    predictor.used_ppg = false;
#endif
}

void fatigue_begin_rest(void)
{
    reset_windows();
    predictor.phase = REST;
    predictor.rest_count = 0;
    memset(predictor.rest_sum, 0, sizeof(predictor.rest_sum));
}

void fatigue_begin_hold(bool calibrating)
{
    reset_windows();
    predictor.phase = calibrating ? CALIBRATION_HOLD : EXERCISE_HOLD;
    if (calibrating) {
        predictor.training_count = 0;
        predictor.candidates = 0;
        predictor.stride = 1;
        predictor.lift_count = 0;
        // Average the valid rest windows to establish the pose baseline.
        for (unsigned int axis = 0; axis < 3; ++axis) {
            predictor.rest[axis] = predictor.rest_count ?
                predictor.rest_sum[axis] / predictor.rest_count : 0.0f;
            predictor.lift[axis] = 0.0f;
        }
    }
}

static unsigned int ring_insert(ring_t *ring, uint32_t time_us,
                                unsigned int capacity, uint32_t period)
{
    // The FFT assumes regularly spaced samples. Restart the count after a gap
    // or a sample that arrives too close to the previous timestamp.
    uint32_t spacing = time_us - ring->last_us;
    if (ring->count && (spacing < period / 2 || spacing > period + period / 2)) {
        ring->count = 0;
    }
    ring->last_us = time_us;
    unsigned int index = ring->next;
    // Ring capacities are powers of two, so masking wraps the write index.
    ring->next = (index + 1) & (capacity - 1);
    if (ring->count < capacity) {
        ++ring->count;
    }
    return index;
}

void fatigue_add_emg(uint32_t sample_us, uint16_t raw)
{
    unsigned int index = ring_insert(&predictor.emg_ring, sample_us,
                                    FATIGUE_EMG_SAMPLES, FATIGUE_EMG_PERIOD_US);
    predictor.emg[index] = raw;
}

void fatigue_add_imu(uint32_t sample_us, const float accel[3], const float gyro[3])
{
    unsigned int index = ring_insert(&predictor.imu_ring, sample_us,
                                    FATIGUE_IMU_SAMPLES, FATIGUE_IMU_PERIOD_US);
    for (unsigned int axis = 0; axis < 3; ++axis) {
        predictor.axes[axis][index] = accel[axis];
        predictor.axes[axis + 3][index] = gyro[axis];
    }
}

#if FATIGUE_ENABLE_PPG
void fatigue_add_ppg(uint32_t sample_us, uint32_t red, uint32_t ir)
{
    // Reset the optical window and partial average on a timing break or
    // near-rail reading. Store one average for every four valid sample pairs.
    uint32_t spacing = sample_us - predictor.ppg_last_us;
    predictor.ppg_last_us = sample_us;
    if (spacing < FATIGUE_PPG_PERIOD_US / 2 || spacing > 2 * FATIGUE_PPG_PERIOD_US) {
        predictor.ppg_ring.count = 0;
        predictor.ppg_partial = 0;
    }
    if (red < 512 || ir < 512 || red >= 262112 || ir >= 262112) {
        predictor.ppg_ring.count = 0;
        predictor.ppg_partial = 0;
        return;
    }
    if (predictor.ppg_partial == 0) {
        predictor.ppg_sum[0] = 0;
        predictor.ppg_sum[1] = 0;
    }
    predictor.ppg_sum[0] += red;
    predictor.ppg_sum[1] += ir;
    if (++predictor.ppg_partial == PPG_DECIMATION) {
        ring_t *ring = &predictor.ppg_ring;
        unsigned int index = ring->next;
        predictor.ppg[0][index] = predictor.ppg_sum[0] / PPG_DECIMATION;
        predictor.ppg[1][index] = predictor.ppg_sum[1] / PPG_DECIMATION;
        ring->next = (index + 1) & (PPG_SAMPLES - 1);
        ring->last_us = sample_us;
        if (ring->count < PPG_SAMPLES) {
            ++ring->count;
        }
        predictor.ppg_partial = 0;
    }
}

int fatigue_ppg_score(void) { return predictor.optical_score; }
bool fatigue_ppg_used(void) { return predictor.used_ppg; }
unsigned int fatigue_ppg_training_windows(void) { return predictor.ppg_training_windows; }
#endif

// In-place radix-2 FFT of the real samples in the shared workspace. Both
// transform sizes reuse the rotation factors for the larger EMG FFT.
static void fft(unsigned int size)
{
    float *real = predictor.real;
    float *imag = predictor.imag;
    for (unsigned int i = 1, reversed = 0; i < size; ++i) {
        unsigned int bit = size >> 1;
        while (reversed & bit) {
            reversed ^= bit;
            bit >>= 1;
        }
        reversed ^= bit;
        if (i < reversed) {
            float swap = real[i];
            real[i] = real[reversed];
            real[reversed] = swap;
        }
    }
    memset(imag, 0, size * sizeof(*imag));
    for (unsigned int width = 2; width <= size; width *= 2) {
        unsigned int half = width / 2;
        unsigned int step = FATIGUE_EMG_SAMPLES / width;
        for (unsigned int base = 0; base < size; base += width) {
            for (unsigned int j = 0; j < half; ++j) {
                unsigned int a = base + j;
                unsigned int b = a + half;
                float c = predictor.cosine[j * step];
                float s = predictor.sine[j * step];
                float r = c * real[b] - s * imag[b];
                float v = c * imag[b] + s * real[b];
                real[b] = real[a] - r;
                imag[b] = imag[a] - v;
                real[a] += r;
                imag[a] += v;
            }
        }
    }
}

static float bin_power(unsigned int k)
{
    return predictor.real[k] * predictor.real[k] + predictor.imag[k] * predictor.imag[k];
}

#if FATIGUE_ENABLE_PPG
static bool ppg_features(uint32_t update_us, float values[2])
{
    const unsigned int n = PPG_SAMPLES;
    if (predictor.ppg_ring.count < n ||
        (int32_t)(update_us - predictor.ppg_ring.last_us) > 7 * (int32_t)FATIGUE_PPG_PERIOD_US) {
        return false;
    }
    const float bin_hz = 1000000.0f / (FATIGUE_PPG_PERIOD_US * PPG_DECIMATION * n);
    const float norm = 2.0f / (0.375f * n * n);
    for (unsigned int channel = 0; channel < 2; ++channel) {
        const uint32_t *readings = predictor.ppg[channel];
        uint32_t sum = 0;
        for (unsigned int i = 0; i < n; ++i) {
            sum += readings[i];
        }
        float mean = (float)sum / n;
        for (unsigned int i = 0; i < n; ++i) {
            unsigned int index = (predictor.ppg_ring.next + i) & (n - 1);
            predictor.real[i] = (readings[index] - mean) * predictor.imu_hann[i];
        }
        fft(n);
        float band = 0.0f, total = 0.0f;
        for (unsigned int k = 1; k * bin_hz <= 8.0f; ++k) {
            float power = bin_power(k);
            total += power;
            if (k * bin_hz >= 0.75f && k * bin_hz <= 3.0f) {
                band += power;
            }
        }
        // Reject flat signals and windows dominated by drift or out-of-band motion.
        // This optical quality check does not establish the presence of a heartbeat.
        if (band * norm < 1.0f || band < 0.08f * total) {
            return false;
        }
        // Use log RMS amplitude in the 0.75 to 3 Hz band relative to mean light.
        values[channel] = logf(sqrtf(band * norm) / mean);
    }
    return true;
}
#endif

static bool emg_features(float values[FEATURES])
{
    const unsigned int n = FATIGUE_EMG_SAMPLES;
    uint32_t sum = 0;
    unsigned int clipped = 0;
    for (unsigned int i = 0; i < n; ++i) {
        uint16_t raw = predictor.emg[i];
        sum += raw;
        clipped += raw < 8 || raw > 4087;
    }
    // Reject a window if more than 1% of the ADC readings are near the rails.
    if (clipped * 100 > n) {
        return false;
    }
    // Read oldest to newest, remove the DC offset, and taper before the FFT.
    float mean = (float)sum / n;
    for (unsigned int i = 0; i < n; ++i) {
        unsigned int index = (predictor.emg_ring.next + i) & (n - 1);
        predictor.real[i] = (predictor.emg[index] - mean) * predictor.emg_hann[i];
    }
    fft(n);
    float clean = 0.0f, line = 0.0f, moment = 0.0f;
    for (unsigned int k = 1; k < n / 2; ++k) {
        if (predictor.emg_bins[k] == 2) {
            float power = bin_power(k);
            clean += power;
            moment += k * power;
        } else if (predictor.emg_bins[k] == 1) {
            line += bin_power(k);
        }
    }
    // One-sided mean square after accounting for periodic Hann window power.
    float band_power = clean * (2.0f / (0.375f * n * n));
    if (band_power < 1.0f || clean < 0.20f * (clean + line)) {
        return false;
    }
    // The EMG features are log band power and log power-weighted mean frequency.
    values[0] = logf(band_power);
    values[1] = logf((moment / clean) * (1000000.0f / (FATIGUE_EMG_PERIOD_US * n)));
    return true;
}

static bool mean_acceleration(float accel[3])
{
    for (unsigned int axis = 0; axis < 3; ++axis) {
        float sum = 0.0f;
        for (unsigned int i = 0; i < FATIGUE_IMU_SAMPLES; ++i) {
            sum += predictor.axes[axis][i];
        }
        accel[axis] = sum / FATIGUE_IMU_SAMPLES;
    }
    // Use mean acceleration as a pose estimate when its magnitude is near 1 g.
    float magnitude_sq = dot3(accel, accel);
    return magnitude_sq >= 0.60f * 0.60f && magnitude_sq <= 1.35f * 1.35f;
}

static void imu_features(float values[FEATURES], const float accel[3])
{
    // Sum motion power from 4 to under 12 Hz across axes for acceleration
    // and rotation. Also measure gyroscope power from 12 through 25 Hz.
    const unsigned int n = FATIGUE_IMU_SAMPLES;
    const float bin_hz = 1000000.0f / (FATIGUE_IMU_PERIOD_US * n);
    float power[3] = {0.0f};
    for (unsigned int axis = 0; axis < 6; ++axis) {
        const float *samples = predictor.axes[axis];
        float mean = 0.0f;
        if (axis < 3) {
            mean = accel[axis];
        } else {
            for (unsigned int i = 0; i < n; ++i) {
                mean += samples[i];
            }
            mean /= n;
        }
        for (unsigned int i = 0; i < n; ++i) {
            unsigned int index = (predictor.imu_ring.next + i) & (n - 1);
            predictor.real[i] = (samples[index] - mean) * predictor.imu_hann[i];
        }
        fft(n);
        for (unsigned int k = 1; k < n / 2 && k * bin_hz <= 25.0f; ++k) {
            float hz = k * bin_hz;
            if (hz >= 4.0f && hz < 12.0f) {
                power[axis < 3 ? 0 : 1] += bin_power(k);
            } else if (hz >= 12.0f && axis >= 3) {
                power[2] += bin_power(k);
            }
        }
    }
    const float norm = 2.0f / (0.375f * n * n);
    values[2] = logf(power[0] * norm + 1e-5f);
    values[3] = logf(power[1] * norm + 0.05f);
    values[4] = logf(power[2] * norm + 0.05f);
}

static float lift_fraction(const float accel[3], const float rest[3], const float lift[3])
{
    // Project the change from rest onto the calibrated lift vector. The
    // reference poses correspond to roughly 0 at rest and 1 at full lift.
    float relative[3];
    for (unsigned int axis = 0; axis < 3; ++axis) {
        relative[axis] = accel[axis] - rest[axis];
    }
    return dot3(relative, lift) / fmaxf(dot3(lift, lift), 0.01f);
}

#if FATIGUE_ENABLE_TRENDS
static void within_hold_features(float values[FEATURES], uint32_t elapsed_us, bool training)
{
    hold_features_t *hold = &predictor.hold;
    bool restart_filters = !hold->initialized || elapsed_us - hold->last_us > 3 * FATIGUE_UPDATE_US;
    // Average the first valid windows for this hold's baseline. If the first
    // exercise window is late, fall back to the baseline saved at calibration.
    if (elapsed_us <= REFERENCE_LIMIT_US && hold->reference_count < REFERENCE_WINDOWS) {
        ++hold->reference_count;
        for (unsigned int j = 0; j < SENSOR_FEATURES; ++j) {
            hold->reference[j] += (values[j] - hold->reference[j]) / hold->reference_count;
        }
    } else if (hold->reference_count == 0) {
        const float *early = training ? values : predictor.model.early_sensor;
        memcpy(hold->reference, early, sizeof(hold->reference));
        hold->reference_count = REFERENCE_WINDOWS;
    }

    for (unsigned int j = 0; j < SENSOR_FEATURES; ++j) {
        float sample = values[j];
        if (restart_filters) {
            hold->recent[j] = hold->slow[j] = sample;
        } else {
            hold->recent[j] += 0.45f * (sample - hold->recent[j]);
            hold->slow[j] += 0.16f * (sample - hold->slow[j]);
        }
        // Compare the faster average with the baseline and the slower average
        // to capture change since the start of the hold and recent change.
        values[SENSOR_FEATURES + j] = hold->recent[j] - hold->reference[j];
        values[2 * SENSOR_FEATURES + j] = hold->recent[j] - hold->slow[j];
    }
    hold->initialized = true;
    hold->last_us = elapsed_us;
}
#endif

static void remember_window(const float values[FEATURES], uint32_t elapsed_us, bool have_ppg)
{
    unsigned int index = predictor.candidates++;
    if (predictor.training_count == TRAIN_WINDOWS) {
        // Compact a long calibration uniformly while retaining its early history.
        // Doubling the stride applies the same spacing to future observations.
        for (unsigned int i = 0; i < TRAIN_WINDOWS / 2; ++i) {
            predictor.training[i] = predictor.training[2 * i];
        }
        predictor.training_count /= 2;
        predictor.stride *= 2;
    }
    if (index % predictor.stride == 0) {
        observation_t *window = &predictor.training[predictor.training_count++];
        memcpy(window->values, values, sizeof(window->values));
        window->elapsed_us = elapsed_us;
        window->have_ppg = have_ppg;
    }
}

static void normalize(const model_t *model, const float values[FEATURES],
                      unsigned int inputs, bool have_ppg, float x[FEATURES])
{
    // Bound the influence of outliers, downweight trends, and represent
    // missing optical features as zero in normalized space.
    for (unsigned int j = 0; j < inputs; ++j) {
        x[j] = (j < BASE_FEATURES || have_ppg) ?
            clamp((values[j] - model->center[j]) * model->scale[j], -3.0f, 3.0f) : 0.0f;
        if (j >= SENSOR_FEATURES && j < BASE_FEATURES) {
            x[j] *= 0.35f;
        }
    }
}

static float network(const model_t *model, const float x[FEATURES], unsigned int inputs,
                     float hidden[HIDDEN])
{
    // One softsign hidden layer and a linear output estimate hold progress.
    float output = model->intercept;
    for (unsigned int i = 0; i < HIDDEN; ++i) {
        float z = model->bias[i];
        for (unsigned int j = 0; j < inputs; ++j) {
            z += model->weight[i][j] * x[j];
        }
        hidden[i] = z / (1.0f + fabsf(z));
        output += model->output[i] * hidden[i];
    }
    return output;
}

static int score_model(const model_t *model, unsigned int inputs, const float features[FEATURES],
                       uint32_t elapsed_us, score_filter_t *filter)
{
    float x[FEATURES], hidden[HIDDEN];
    normalize(model, features, inputs, true, x);
    // Elapsed time relative to the calibrated hold gives the baseline score.
    // The sensor estimate adjusts it, with more weight on positive differences.
    float progress = elapsed_us / model->duration_us;
    float clock = clamp(progress, 0.0f, 1.0f);
    float observed = clamp(network(model, x, inputs, hidden), 0.0f, 1.0f);
    float difference = observed - clock;
#if FATIGUE_ENABLE_TRENDS
    float correction = 0.40f * difference + 0.30f * fmaxf(difference, 0.0f);
    // Only extrapolate past the calibrated duration with evidence of fatigue.
    float extrapolation = clamp(progress - 1.0f, 0.0f, 0.20f) * clamp((observed - 0.35f) / 0.35f, 0.0f, 1.0f);
    float estimate = clamp(clock + correction + extrapolation, 0.0f, 1.0f);
#else
    float correction = clamp(0.40f * difference + 0.25f * fmaxf(difference, 0.0f), -0.20f, 0.30f);
    float estimate = clamp(progress + correction, 0.0f, 1.0f);
#endif
    filter->smoothed = filter->have_score ? 0.65f * estimate + 0.35f * filter->smoothed : estimate;
    filter->have_score = true;
    return (int)(100.0f * filter->smoothed + 0.5f);
}

int fatigue_update(uint32_t update_us, uint32_t elapsed_us)
{
#if FATIGUE_ENABLE_PPG
    predictor.optical_score = FATIGUE_UNAVAILABLE;
    predictor.used_ppg = false;
#endif
    // Each update needs a full, recent IMU window to estimate pose.
    if (predictor.phase == IDLE || predictor.imu_ring.count < FATIGUE_IMU_SAMPLES ||
        (int32_t)(update_us - predictor.imu_ring.last_us) > 2 * (int32_t)FATIGUE_IMU_PERIOD_US) {
        return FATIGUE_UNAVAILABLE;
    }
    float accel[3];
    if (!mean_acceleration(accel)) {
        return FATIGUE_UNAVAILABLE;
    }
    // Rest updates build the pose baseline from IMU data alone.
    if (predictor.phase == REST) {
        for (unsigned int axis = 0; axis < 3; ++axis) {
            predictor.rest_sum[axis] += accel[axis];
        }
        ++predictor.rest_count;
        return FATIGUE_UNAVAILABLE;
    }
    if (elapsed_us < FATIGUE_SETTLE_US || predictor.emg_ring.count < FATIGUE_EMG_SAMPLES ||
        (int32_t)(update_us - predictor.emg_ring.last_us) > 2 * (int32_t)FATIGUE_EMG_PERIOD_US) {
        return FATIGUE_UNAVAILABLE;
    }

    bool training = predictor.phase == CALIBRATION_HOLD;
    const model_t *model = &predictor.model;
    if ((!training && model->duration_us == 0.0f) || (training && predictor.rest_count < 2)) {
        return FATIGUE_UNAVAILABLE;
    }
    float features[FEATURES] = {0};
    if (!emg_features(features)) {
        return FATIGUE_UNAVAILABLE;
    }
    // Learn the lift vector from up to four early windows with a substantial
    // change in mean acceleration from the resting pose.
    if (training && predictor.lift_count < 4 && elapsed_us <= 10000000u) {
        float candidate[3];
        for (unsigned int axis = 0; axis < 3; ++axis) {
            candidate[axis] = accel[axis] - predictor.rest[axis];
        }
        if (dot3(candidate, candidate) >= 0.16f * 0.16f) {
            ++predictor.lift_count;
            for (unsigned int axis = 0; axis < 3; ++axis) {
                predictor.lift[axis] += (candidate[axis] - predictor.lift[axis]) / predictor.lift_count;
            }
        }
    }
    if (training && predictor.lift_count == 0) {
        return FATIGUE_UNAVAILABLE;
    }
    const float *rest = training ? predictor.rest : model->rest;
    const float *lift = training ? predictor.lift : model->lift;
    // Require the arm to remain lifted. Loss of lift is itself a model input.
    float height = lift_fraction(accel, rest, lift);
    if (height < 0.30f) {
        return FATIGUE_UNAVAILABLE;
    }
    imu_features(features, accel);
    features[5] = 1.0f - height;
#if FATIGUE_ENABLE_TRENDS
    within_hold_features(features, elapsed_us, training);
#endif
    bool have_ppg = false;
#if FATIGUE_ENABLE_PPG
    have_ppg = (training || predictor.optical_model.duration_us > 0.0f) &&
               ppg_features(update_us, features + BASE_FEATURES);
#endif
    // Save valid calibration windows for fitting when the user presses stop.
    if (training) {
        remember_window(features, elapsed_us, have_ppg);
        return FATIGUE_UNAVAILABLE;
    }

    int base = score_model(model, BASE_FEATURES, features, elapsed_us, &predictor.base_filter);
#if FATIGUE_ENABLE_PPG
    predictor.used_ppg = have_ppg;
    if (have_ppg) {
        predictor.optical_score = score_model(&predictor.optical_model, FEATURES, features, elapsed_us,
                                              &predictor.optical_filter);
    } else {
        // Carry the base filter into the next optical estimate for continuity.
        predictor.optical_score = base;
        predictor.optical_filter = predictor.base_filter;
    }
#endif
    return base;
}

static void fit_model(model_t *fit, unsigned int inputs, uint32_t hold_us, unsigned int count)
{
    *fit = (model_t){0};
    fit->duration_us = (float)hold_us;
    memcpy(fit->rest, predictor.rest, sizeof(fit->rest));
    memcpy(fit->lift, predictor.lift, sizeof(fit->lift));
#if FATIGUE_ENABLE_TRENDS
    memcpy(fit->early_sensor, predictor.hold.reference, sizeof(fit->early_sensor));
#endif
    // Floors on standard deviation keep nearly constant features from being
    // amplified during normalization.
    const float scale_floor[] = {
        0.35f, 0.12f, 0.60f, 0.60f, 0.60f, 0.12f, // Calibrated sensor levels.
#if FATIGUE_ENABLE_TRENDS
        0.35f, 0.12f, 0.60f, 0.60f, 0.60f, 0.12f, // Change since the start of this hold.
        0.25f, 0.08f, 0.45f, 0.45f, 0.45f, 0.10f, // Recent change.
#endif
        0.35f, 0.35f,                               // Optional red and IR features.
    };
    for (unsigned int j = 0; j < inputs; ++j) {
        float sum = 0.0f, square = 0.0f;
        unsigned int usable = 0;
        for (unsigned int i = 0; i < count; ++i) {
            if (j >= BASE_FEATURES && !predictor.training[i].have_ppg) {
                continue;
            }
            float value = predictor.training[i].values[j];
            sum += value;
            square += value * value;
            ++usable;
        }
        fit->center[j] = sum / usable;
        float variance = square / usable - fit->center[j] * fit->center[j];
        fit->scale[j] = 1.0f / sqrtf(fmaxf(variance, scale_floor[j] * scale_floor[j]));
    }

    fit->intercept = 0.5f;
    uint32_t seed = 42;
    for (unsigned int i = 0; i < HIDDEN; ++i) {
        for (unsigned int j = 0; j < SENSOR_FEATURES; ++j) {
            seed = 1664525u * seed + 1013904223u;
            fit->weight[i][j] = ((float)(seed >> 24) / 255.0f - 0.5f) * 0.50f;
        }
    }
    // Full-batch gradient descent uses each window's fraction of the total
    // hold time as its training target. The stop press defines the endpoint.
    const float l2 = 0.02f;
    const float step = 0.30f / count;
    for (unsigned int epoch = 0; epoch < TRAIN_EPOCHS; ++epoch) {
        float dw[HIDDEN][FEATURES] = {{0}}, db[HIDDEN] = {0}, dout[HIDDEN] = {0}, di = 0.0f;
        for (unsigned int i = 0; i < count; ++i) {
            float x[FEATURES], hidden[HIDDEN];
            const observation_t *window = &predictor.training[i];
            normalize(fit, window->values, inputs, window->have_ppg, x);
            float target = window->elapsed_us / fit->duration_us;
            float error = clamp(network(fit, x, inputs, hidden) - target, -0.25f, 0.25f);
            di += error;
            for (unsigned int h = 0; h < HIDDEN; ++h) {
                dout[h] += error * hidden[h];
                float slope = 1.0f - fabsf(hidden[h]);
                float gradient = error * fit->output[h] * slope * slope;
                db[h] += gradient;
                for (unsigned int j = 0; j < inputs; ++j) {
                    dw[h][j] += gradient * x[j];
                }
            }
        }
        fit->intercept -= step * di;
        for (unsigned int h = 0; h < HIDDEN; ++h) {
            fit->output[h] -= step * dout[h] + 0.30f * l2 * fit->output[h];
            fit->bias[h] -= step * db[h];
            for (unsigned int j = 0; j < inputs; ++j) {
                fit->weight[h][j] -= step * dw[h][j] + 0.30f * l2 * fit->weight[h][j];
            }
        }
    }
}

bool fatigue_finish_calibration(uint32_t hold_us)
{
    if (predictor.phase != CALIBRATION_HOLD) {
        return false;
    }
    predictor.phase = IDLE;
    unsigned int count = predictor.training_count;
    if (hold_us < 20000000u || predictor.lift_count < 3) {
        return false;
    }
    // Keep the post-failure lowering motion out of the fit.
    while (count > 0 && predictor.training[count - 1].elapsed_us > hold_us - 1500000u) {
        --count;
    }
    // Require enough observations from early through late in the hold before
    // replacing the previous fit.
    if (count < MIN_TRAIN_WINDOWS || predictor.training[0].elapsed_us > 10000000u ||
        predictor.training[count - 1].elapsed_us < 0.65f * hold_us) {
        return false;
    }

    fit_model(&predictor.model, BASE_FEATURES, hold_us, count);
#if FATIGUE_ENABLE_PPG
    unsigned int optical_windows = 0;
    for (unsigned int i = 0; i < count; ++i) {
        optical_windows += predictor.training[i].have_ppg;
    }
    predictor.ppg_training_windows = optical_windows;
    predictor.optical_model.duration_us = 0.0f;
    // Train the optional optical model only when enough windows contain usable PPG.
    if (optical_windows >= MIN_TRAIN_WINDOWS) {
        fit_model(&predictor.optical_model, FEATURES, hold_us, count);
    }
#endif
    return true;
}

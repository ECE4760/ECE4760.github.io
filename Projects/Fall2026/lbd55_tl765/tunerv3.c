/*
 * Guitar tuner mounted on a capo
 * Core 0 samples the input and draws the pitch and spectrum on a 640x480 VGA
 * display. Turn the encoder to choose a reference note. Core 1 plays it
 * while the encoder button is held.
 *
 * VGA wiring
 *   GPIO 16 -> HSync
 *   GPIO 17 -> VSync
 *   GPIO 18 -> green through 470 ohms
 *   GPIO 19 -> green through 330 ohms
 *   GPIO 20 -> blue through 330 ohms
 *   GPIO 21 -> red through 330 ohms
 *   Pico GND -> VGA GND
 *
 * Audio wiring
 *   GPIO 4, 5, 6, 7 -> SPI0 MISO, CS, SCK, MOSI
 *   GPIO 27 -> audio input (0-3.3 V, ADC channel 1)
 *
 * Encoder wiring
 *   GPIO 28 -> A
 *   GPIO 22 -> B
 *   GPIO 26 -> push button (active low)
 *
 * VGA uses PIO0 state machines 0-2, four DMA channels, and a 153,600-byte
 * framebuffer. ADC capture uses two additional DMA channels.
 */

#include "VGA/vga16_graphics_v3.h"

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/time.h"
#include "pico/multicore.h"

#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/adc.h"
#include "hardware/spi.h"
#include "hardware/irq.h"

#include "pt_cornell_rp2040_v1_4.h"

// 16.15 fixed-point arithmetic.
typedef signed int fix15;
#define multfix15(a, b) ((fix15)((((signed long long)(a)) * ((signed long long)(b))) >> 15))
#define float2fix15(a) ((fix15)((a) * 32768.0))
#define int2fix15(a) ((fix15)(a << 15))
#define fix2int15(a) ((int)(a >> 15))

#define ADC_CHANNEL 1
#define ADC_PIN 27
#define SAMPLE_RATE_HZ 10000.0
#define ADC_CLOCK_HZ 48000000.0

#define NUM_SAMPLES 1024
#define LOG2_NUM_SAMPLES 10
#define FFT_REVERSE_SHIFT 6  // Use the top 10 bits of the reversed index

int sample_chan;   // Reads the ADC FIFO.
int control_chan;  // Rewinds and restarts the capture channel.

fix15 zero_point_4 = float2fix15(0.4);

uint8_t sample_array[NUM_SAMPLES];

fix15 fr[NUM_SAMPLES];  // Real component of the FFT.
fix15 fi[NUM_SAMPLES];  // Imaginary component of the FFT.
fix15 Sinewave[NUM_SAMPLES];
fix15 window[NUM_SAMPLES];  // Hann window for the spectrum

uint8_t *sample_address_pointer = &sample_array[0];

// In-place fixed-point FFT from Hunter Adams's audio FFT demo.
// https://vanhunteradams.com/FFT/FFT.html
void FFTfix(fix15 fr[], fix15 fi[])
{
    unsigned short m;
    unsigned short mr;
    fix15 tr, ti;
    int i, j;
    int L;
    int k;
    int istep;
    fix15 wr, wi;
    fix15 qr, qi;

    // Bit reversal adapted from Sean Anderson's Bit Twiddling Hacks.
    // https://graphics.stanford.edu/~seander/bithacks.html#BitReverseObvious
    for (m = 1; m < (NUM_SAMPLES - 1); m++) {
        mr = ((m >> 1) & 0x5555) | ((m & 0x5555) << 1);
        mr = ((mr >> 2) & 0x3333) | ((mr & 0x3333) << 2);
        mr = ((mr >> 4) & 0x0F0F) | ((mr & 0x0F0F) << 4);
        mr = ((mr >> 8) & 0x00FF) | ((mr & 0x00FF) << 8);
        mr >>= FFT_REVERSE_SHIFT;
        if (mr <= m) {
            continue;
        }

        tr = fr[m];
        fr[m] = fr[mr];
        fr[mr] = tr;
        ti = fi[m];
        fi[m] = fi[mr];
        fi[mr] = ti;
    }

    // Danielson-Lanczos FFT adapted from Tom Roberts (1989) and
    // Malcolm Slaney (1994, malcolm@interval.com).
    L = 1;
    k = LOG2_NUM_SAMPLES - 1;
    while (L < NUM_SAMPLES) {
        istep = L << 1;
        for (m = 0; m < L; ++m) {
            j = m << k;
            // A quarter turn in the sine table gives us cosine
            wr = Sinewave[j + NUM_SAMPLES / 4];
            wi = -Sinewave[j];

            // Halve each stage so the fixed-point values don't grow
            wr >>= 1;
            wi >>= 1;
            for (i = m; i < NUM_SAMPLES; i += istep) {
                j = i + L;
                tr = multfix15(wr, fr[j]) - multfix15(wi, fi[j]);
                ti = multfix15(wr, fi[j]) + multfix15(wi, fr[j]);
                qr = fr[i] >> 1;
                qi = fi[i] >> 1;
                fr[j] = qr - tr;
                fi[j] = qi - ti;
                fr[i] = qr + tr;
                fi[i] = qi + ti;
            }
        }
        --k;
        L = istep;
    }
}

// Look for notes from about 50 Hz to 1.4 kHz
enum {
    PITCH_MIN_LAG = 7,
    PITCH_MAX_LAG = 200,
    CORRELATION_LENGTH = NUM_SAMPLES - PITCH_MAX_LAG - 1
};

static uint8_t pitch_frame[NUM_SAMPLES];

static float correlation_peak(const float *correlation, int lag, float *period)
{
    float left = correlation[lag - 1];
    float center = correlation[lag];
    float right = correlation[lag + 1];
    if (center <= left || center < right) {
        return 0.0f;
    }

    // Fit a curve through the three points to find the peak between lags
    float curvature = left - 2.0f * center + right;
    float offset = 0.5f * (left - right) / curvature;

    *period = lag + offset;
    return fminf(1.0f, center - 0.25f * (left - right) * offset);
}

static float estimate_pitch_hz(const uint8_t *samples)
{
    // Keep these arrays off the stack
    static int16_t centered[NUM_SAMPLES];
    static float correlation[PITCH_MAX_LAG + 2];

    const float minimum_rms = 2.0f;  // Minimum input level in 8-bit ADC counts
    const float minimum_correlation = 0.75f;
    const float peak_tolerance = 0.025f;

    // Center the samples around zero
    int sum = 0;
    for (int i = 0; i < NUM_SAMPLES; ++i) {
        sum += samples[i];
    }
    int mean = (sum + NUM_SAMPLES / 2) / NUM_SAMPLES;
    for (int i = 0; i < NUM_SAMPLES; ++i) {
        centered[i] = samples[i] - mean;
    }

    int32_t reference_energy = 0;
    for (int i = 0; i < CORRELATION_LENGTH; ++i) {
        reference_energy += centered[i] * centered[i];
    }
    if (reference_energy < minimum_rms * minimum_rms * CORRELATION_LENGTH) {
        return 0.0f;
    }

    // Slide the second window one sample at a time. Add the new sample's
    // energy and drop the old one's so we can normalize each match.
    int32_t delayed_energy = reference_energy;
    for (int lag = 1; lag <= PITCH_MAX_LAG + 1; ++lag) {
        int outgoing = centered[lag - 1];
        int incoming = centered[lag + CORRELATION_LENGTH - 1];
        delayed_energy += incoming * incoming - outgoing * outgoing;
        if (lag < PITCH_MIN_LAG - 1) {
            continue;
        }

        int32_t dot_product = 0;
        for (int i = 0; i < CORRELATION_LENGTH; ++i) {
            dot_product += centered[i] * centered[i + lag];
        }
        correlation[lag] = delayed_energy > 0
            ? dot_product / sqrtf((float)reference_energy * delayed_energy)
            : 0.0f;
    }

    float best_score = minimum_correlation;
    for (int lag = PITCH_MIN_LAG; lag <= PITCH_MAX_LAG; ++lag) {
        float period;
        best_score = fmaxf(best_score, correlation_peak(correlation, lag, &period));
    }

    // Start with the shortest repeat. If a longer repeat matches much
    // better, it can help us avoid reporting an octave too high.
    float required_score = fmaxf(minimum_correlation, best_score - peak_tolerance);
    for (int lag = PITCH_MIN_LAG; lag <= PITCH_MAX_LAG; ++lag) {
        float period;
        if (correlation_peak(correlation, lag, &period) >= required_score) {
            return (float)SAMPLE_RATE_HZ / period;
        }
    }
    return 0.0f;
}

// DAC pins and channel command from the sound demo
enum {
    DAC_MISO_PIN = 4,
    DAC_CS_PIN = 5,
    DAC_SCK_PIN = 6,
    DAC_MOSI_PIN = 7,
    ENCODER_A_PIN = 28,
    ENCODER_B_PIN = 22,
    REFERENCE_BUTTON_PIN = 26,
    DAC_MIDPOINT = 2048,
    DAC_TONE_AMPLITUDE = 512,
    DAC_WRITE_CHANNEL_B = 0xb000,
    REFERENCE_SAMPLE_US = 50,
    ENCODER_DEBOUNCE_US = 3000,
    BUTTON_DEBOUNCE_US = 20000,
    REFERENCE_LOWEST_NOTE = 36,   // C2
    A4_NOTE = 69,
    REFERENCE_HIGHEST_NOTE = 88   // E6
};

static const char *const note_names[] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

static _Atomic int reference_note = A4_NOTE;
static uint32_t reference_phase_steps[REFERENCE_HIGHEST_NOTE - REFERENCE_LOWEST_NOTE + 1];
static uint32_t last_encoder_edge_us;

// Bump this when the tone starts or stops. Odd means it's playing.
// Core 0 checks both ends of a capture so it can also catch a tone that
// started and stopped during the same frame.
static _Atomic uint32_t reference_epoch;

static uint32_t phase_step_for_note(int midi_note)
{
    double target_hz = 440.0 * exp2((midi_note - A4_NOTE) / 12.0);

    // One cycle wraps the 32-bit phase. Work out how far it moves per sample.
    return (uint32_t)(target_hz * 4294967296.0 *
                      (REFERENCE_SAMPLE_US / 1000000.0) + 0.5);
}

static void write_dac_sample(uint16_t sample)
{
    uint16_t word = DAC_WRITE_CHANNEL_B | sample;
    spi_write16_blocking(spi0, &word, 1);
}

static void encoder_callback(uint gpio, uint32_t events)
{
    if (gpio != ENCODER_A_PIN || !(events & GPIO_IRQ_EDGE_FALL)) {
        return;
    }

    uint32_t now_us = time_us_32();
    uint32_t elapsed_us = now_us - last_encoder_edge_us;
    last_encoder_edge_us = now_us;
    if (elapsed_us < ENCODER_DEBOUNCE_US) {
        return;
    }

    // Read B on A's falling edge to get the direction, like in Lab 2
    int step = gpio_get(ENCODER_B_PIN) ? 1 : -1;
    int next_note = atomic_load(&reference_note) + step;
    if (next_note >= REFERENCE_LOWEST_NOTE && next_note <= REFERENCE_HIGHEST_NOTE) {
        atomic_store(&reference_note, next_note);
    }
}

static void init_reference_tone(void)
{
    spi_init(spi0, 800000);
    spi_set_format(spi0, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(DAC_MISO_PIN, GPIO_FUNC_SPI);
    gpio_set_function(DAC_CS_PIN, GPIO_FUNC_SPI);
    gpio_set_function(DAC_SCK_PIN, GPIO_FUNC_SPI);
    gpio_set_function(DAC_MOSI_PIN, GPIO_FUNC_SPI);
    write_dac_sample(DAC_MIDPOINT);

    // Work this out once so core 1 can switch notes between DAC samples
    for (int note = REFERENCE_LOWEST_NOTE; note <= REFERENCE_HIGHEST_NOTE; ++note) {
        reference_phase_steps[note - REFERENCE_LOWEST_NOTE] = phase_step_for_note(note);
    }

    gpio_init(REFERENCE_BUTTON_PIN);
    gpio_set_dir(REFERENCE_BUTTON_PIN, GPIO_IN);
    gpio_pull_up(REFERENCE_BUTTON_PIN);
    gpio_init(ENCODER_A_PIN);
    gpio_set_dir(ENCODER_A_PIN, GPIO_IN);
    gpio_pull_up(ENCODER_A_PIN);
    gpio_init(ENCODER_B_PIN);
    gpio_set_dir(ENCODER_B_PIN, GPIO_IN);
    gpio_pull_up(ENCODER_B_PIN);

    last_encoder_edge_us = time_us_32() - ENCODER_DEBOUNCE_US;
    gpio_set_irq_enabled_with_callback(ENCODER_A_PIN, GPIO_IRQ_EDGE_FALL, true,
                                       encoder_callback);
}

static bool reference_tone_was_off(uint32_t start_generation, uint32_t end_generation)
{
    return start_generation == end_generation && (start_generation & 1u) == 0;
}

void core1_entry(void)
{
    bool last_pin_pressed = false;
    bool button_pressed = false;
    uint64_t pin_changed_us = 0;
    uint64_t next_sample_us = 0;
    uint32_t generation = 0;
    uint32_t phase = 0;

    while (true) {
        uint64_t now_us = time_us_64();
        bool pin_pressed = !gpio_get(REFERENCE_BUTTON_PIN);
        if (pin_pressed != last_pin_pressed) {
            last_pin_pressed = pin_pressed;
            pin_changed_us = now_us;
        }

        // Wait for the button to settle
        if (last_pin_pressed != button_pressed &&
            now_us - pin_changed_us >= BUTTON_DEBOUNCE_US) {
            button_pressed = last_pin_pressed;
            if (button_pressed) {
                phase = 0;
                next_sample_us = now_us;
            } else {
                write_dac_sample(DAC_MIDPOINT);
            }
            atomic_store(&reference_epoch, ++generation);
        }

        if (!button_pressed) {
            sleep_us(1000);
            continue;
        }

        // The top 10 bits pick an entry in the sine table
        uint32_t table_index = phase >> (32 - LOG2_NUM_SAMPLES);
        int sample = DAC_MIDPOINT + Sinewave[table_index] * DAC_TONE_AMPLITUDE / 32768;
        write_dac_sample((uint16_t)sample);
        int note = atomic_load(&reference_note);
        phase += reference_phase_steps[note - REFERENCE_LOWEST_NOTE];

        // Use the last deadline so a late sample doesn't shift the whole tone
        next_sample_us += REFERENCE_SAMPLE_US;
        busy_wait_until(from_us_since_boot(next_sample_us));
    }
}

static void format_pitch(char *text, size_t size, float hz, uint64_t now_us)
{
    static int previous_note = -1;
    static float displayed_pitch;
    static uint64_t last_valid_us;
    static bool has_valid_reading;
    const uint64_t readout_hold_us = 5000000;

    if (hz <= 0.0f) {
        previous_note = -1;
        // Leave the last note on screen for up to five seconds
        if (has_valid_reading && now_us - last_valid_us < readout_hold_us) {
            return;
        }
        has_valid_reading = false;
        snprintf(text, size, "--");
        return;
    }

    float midi_pitch = A4_NOTE + 12.0f * log2f(hz / 440.0f);
    int midi_note = (int)roundf(midi_pitch);
    // Smooth small changes so the cents don't flicker. Follow a new
    // note or a jump of more than six cents right away.
    if (midi_note == previous_note && fabsf(midi_pitch - displayed_pitch) <= 0.06f) {
        displayed_pitch += 0.5f * (midi_pitch - displayed_pitch);
        hz *= exp2f((displayed_pitch - midi_pitch) / 12.0f);
    } else {
        displayed_pitch = midi_pitch;
    }
    previous_note = midi_note;
    last_valid_us = now_us;
    has_valid_reading = true;

    int cents = (int)roundf(100.0f * (displayed_pitch - midi_note));
    snprintf(text, size, "%s%d  %.1f Hz  %+d c",
             note_names[midi_note % 12], midi_note / 12 - 1, hz, cents);
}

enum {
    PITCH_TEXT_X = 250,
    PITCH_TEXT_Y = 20,
    PITCH_TEXT_WIDTH = 390,
    PITCH_TEXT_HEIGHT = 16,
    REFERENCE_TEXT_Y = 39,
    REFERENCE_TEXT_WIDTH = 90,
    REFERENCE_TEXT_HEIGHT = 9,
    SPECTRUM_X_OFFSET = 59,
    SPECTRUM_TOP_Y = 50,
    SPECTRUM_BOTTOM_Y = 479,
    SPECTRUM_HEIGHT = SPECTRUM_BOTTOM_Y - SPECTRUM_TOP_Y,
    SPECTRUM_FIRST_BIN = 5,
    SPECTRUM_GAIN = 36
};

static void draw_reference_note(int note)
{
    char text[16];
    snprintf(text, sizeof text, "Reference: %s%d", note_names[note % 12], note / 12 - 1);

    fillRect(PITCH_TEXT_X, REFERENCE_TEXT_Y, REFERENCE_TEXT_WIDTH, REFERENCE_TEXT_HEIGHT, BLACK);
    setCursor(PITCH_TEXT_X, REFERENCE_TEXT_Y);
    setTextSize(1);
    writeString(text);
}

static PT_THREAD(tuner_thread(struct pt *pt))
{
    PT_BEGIN(pt);

    printf("Starting capture\n");
    uint32_t capture_generation = atomic_load(&reference_epoch);
    dma_start_channel_mask(1u << sample_chan);
    adc_run(true);

    setTextColor(WHITE);
    setCursor(PITCH_TEXT_X, 0);
    setTextSize(2);
    writeString("Detected pitch");

    int displayed_reference_note = atomic_load(&reference_note);
    draw_reference_note(displayed_reference_note);

    static char freqtext[40];
    while (true) {
        dma_channel_wait_for_finish_blocking(sample_chan);

        // Copy the frame first. DMA can then reuse its buffer while we
        // work on the copy for both pitch detection and the spectrum.
        memcpy(pitch_frame, sample_array, sizeof pitch_frame);
        uint32_t frame_start_generation = capture_generation;
        capture_generation = atomic_load(&reference_epoch);
        dma_channel_start(control_chan);

        // Skip pitch detection if the frame might contain our own tone
        bool can_update_pitch =
            reference_tone_was_off(frame_start_generation, capture_generation);
        float pitch_hz = can_update_pitch ? estimate_pitch_hz(pitch_frame) : 0.0f;

        // Taper the ends so a sharp cut doesn't smear the spectrum
        for (int i = 0; i < NUM_SAMPLES; ++i) {
            fr[i] = multfix15(int2fix15((int)pitch_frame[i]), window[i]);
            fi[i] = 0;
        }
        FFTfix(fr, fi);

        // Check again before showing the result in case playback started
        if (can_update_pitch &&
            reference_tone_was_off(frame_start_generation, atomic_load(&reference_epoch))) {
            format_pitch(freqtext, sizeof freqtext, pitch_hz, time_us_64());
        }
        int note = atomic_load(&reference_note);
        if (note != displayed_reference_note) {
            draw_reference_note(note);
            displayed_reference_note = note;
        }

        fillRect(PITCH_TEXT_X, PITCH_TEXT_Y, PITCH_TEXT_WIDTH, PITCH_TEXT_HEIGHT, BLACK);
        setCursor(PITCH_TEXT_X, PITCH_TEXT_Y);
        setTextSize(2);
        writeString(freqtext);

        for (int bin = SPECTRUM_FIRST_BIN; bin < NUM_SAMPLES / 2; ++bin) {
            fix15 real = abs(fr[bin]);
            fix15 imaginary = abs(fi[bin]);
            fix15 magnitude = MAX(real, imaginary) +
                multfix15(MIN(real, imaginary), zero_point_4);
            int height = fix2int15(multfix15(magnitude, int2fix15(SPECTRUM_GAIN)));
            height = MIN(height, SPECTRUM_HEIGHT);

            int x = SPECTRUM_X_OFFSET + bin;
            drawVLine(x, SPECTRUM_TOP_Y, SPECTRUM_HEIGHT, BLACK);
            if (height > 0) {
                drawVLine(x, SPECTRUM_BOTTOM_Y - height, height, WHITE);
            }
        }
    }

    PT_END(pt);
}

int main(void)
{
    stdio_init_all();
    initVGA();
    init_reference_tone();

    adc_gpio_init(ADC_PIN);
    adc_init();
    adc_select_input(ADC_CHANNEL);
    adc_fifo_setup(
        true,   // Enable the ADC FIFO.
        true,   // Enable DMA requests.
        1,      // Request a transfer whenever the FIFO contains a sample.
        false,  // Omit the conversion error flag.
        true    // Shift each sample to 8 bits before pushing it to the FIFO.
    );
    adc_set_clkdiv(ADC_CLOCK_HZ / SAMPLE_RATE_HZ);

    for (int index = 0; index < NUM_SAMPLES; ++index) {
        double angle = 6.283 * (float)index / (float)NUM_SAMPLES;
        Sinewave[index] = float2fix15(sin(angle));
        window[index] = float2fix15(0.5 * (1.0 - cos(angle)));
    }

    sample_chan = dma_claim_unused_channel(true);
    control_chan = dma_claim_unused_channel(true);

    dma_channel_config adc_dma_config = dma_channel_get_default_config(sample_chan);
    dma_channel_config restart_dma_config = dma_channel_get_default_config(control_chan);

    channel_config_set_transfer_data_size(&adc_dma_config, DMA_SIZE_8);
    channel_config_set_read_increment(&adc_dma_config, false);
    channel_config_set_write_increment(&adc_dma_config, true);
    channel_config_set_dreq(&adc_dma_config, DREQ_ADC);
    dma_channel_configure(
        sample_chan,
        &adc_dma_config,
        sample_array,
        &adc_hw->fifo,
        NUM_SAMPLES,
        false
    );

    // Put the DMA write pointer back at the start, then start the next capture
    channel_config_set_transfer_data_size(&restart_dma_config, DMA_SIZE_32);
    channel_config_set_read_increment(&restart_dma_config, false);
    channel_config_set_write_increment(&restart_dma_config, false);
    channel_config_set_chain_to(&restart_dma_config, sample_chan);
    dma_channel_configure(
        control_chan,
        &restart_dma_config,
        &dma_hw->ch[sample_chan].write_addr,
        &sample_address_pointer,
        1,
        false
    );

    multicore_launch_core1(core1_entry);

    pt_add_thread(tuner_thread);
    pt_schedule_start;
    return 0;
}

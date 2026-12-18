/**
 * V. Hunter Adams
 * DDS of sine wave on MCP4822 DAC w/ ISR
 *
 * This program also implements the
 * Sliding Windowed Infinite Fourier Transform (SWIFT)
 * and the slightly lower noise version, alpha-SWIFT
 *
 * SWIFT is then used to build a phase-vocoder pitch shifter
 *
 *
 * Logan L. Grado, Matthew D. Johnson, and Theoden I. Netoff
 *  Digital Object Identifier 10.1109/MSP.2017.2718039
 *  https://ieeexplore.ieee.org/document/8026592
 *
 * A bank of digital, complex, resonaters each with the appropriate window
 * copmputes a complete fourier transform at each input sample time.
 * Sample rate in 16 KHz.

 *  - GPIO 28 ADC input
 * in this example, input cam from a laptop through a high-pass biased to Vdd/2
 *
 * The above Disclaimer was taken from Bruce Land's code which implements
 * a swift phase vocoder. His full code is available on his pico page
 *
 *
 * Modified example code from Raspberry Pi
 * Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * DAC CONNECTIONS
   GPIO 5 (pin 7) Chip select
   GPIO 6 (pin 9) SCK/spi0_sclk
   GPIO 7 (pin 10) MOSI/spi0_tx
   GPIO 2 (pin 4) GPIO output for timing ISR
   3.3v (pin 36) -> VCC on DAC
   GND (pin 3)  -> GND on DAC

 * KEYPAD CONNECTIONS
 *  - GPIO 9   -->  330 ohms  --> Pin 1 (button row 1)
 *  - GPIO 10  -->  330 ohms  --> Pin 2 (button row 2)
 *  - GPIO 11  -->  330 ohms  --> Pin 3 (button row 3)
 *  - GPIO 12  -->  330 ohms  --> Pin 4 (button row 4)
 *  - GPIO 13  -->     Pin 5 (button col 1)
 *  - GPIO 14  -->     Pin 6 (button col 2)
 *  - GPIO 15  -->     Pin 7 (button col 3)
 *
 * SERIAL CONNECTIONS
 *  - GPIO 0        -->     UART RX (white)
 *  - GPIO 1        -->     UART TX (green)
 *  - RP2040 GND    -->     UART GND
 *
 * LED CONNECTIONS
 *  - GPIO 2        -->     YELLOW (Centered Potentiometer)
 *  - GPIO 3        -->     GREEN  (Right Guess)
 *  - GPIO 4        -->     RED    (Wrong Guess)
 *
 * POTENTIOMETER/MICROPHONE CONNECTIONS
 *  - GPIO 26       -->     ADC0 (POTENTIOMETER)
 *  - GPIO 27       -->     ADC1 (MICROPHONE)
 */

#include "VGA_Display/vga16_graphics_v3.h"
#include <stdio.h>
#include <math.h>
#include "pico/stdlib.h"
#include "hardware/timer.h"
#include "hardware/irq.h"
#include "hardware/spi.h"
#include "hardware/vreg.h" //Pico Specific

// added from ADC_demo
#include "hardware/gpio.h"
#include "hardware/adc.h"
#include <string.h>
#include "stdlib.h"

// added from keypad
#include "pico/multicore.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/sync.h"
#include "hardware/clocks.h"

// Globals
// protothreads header
#include "pt_cornell_rp2040_v1_4.h"
#include "pico/rand.h"

// Added in for semaphore usage
#include "pico/sync.h"

// Core 1 stuff
#define DSP_NONE 0
#define DSP_RANDOM 1
#define DSP_PREVIEW 2

static semaphore_t dsp_start_sem; // Tells Core 1 to start processing
static semaphore_t dsp_done_sem;  // Tells Core 0 that Core 1 is done processing

// Core 0 prepares these values before waking Core 1
static volatile float dsp_requested_ratio = 1.0f;
static volatile int dsp_busy = 0;

// Only Core 0 changes these
static int dsp_requested_mode = DSP_NONE;
static int dsp_prepared_mode = DSP_NONE;
static float random_ratio = 1.0f;

// LED toggle and ADCs
#define LED_PIN 25 // Kept in to determine if there was power outputted after a BOOTSEL load
#define ADC_PIN_POTENTIOMETER 26
#define ADC_PIN_MICROPHONE 27
#define ADC_MUX 0

// for audio ISR that handles mic
#define AUDIO_ALARM_NUM 2
#define AUDIO_ALARM_IRQ timer_hardware_alarm_get_irq_num(timer_hw, AUDIO_ALARM_NUM)
#define AUDIO_FS 20000
#define AUDIO_DELAY 50

#define N_FREQ 48 // number of desired freq in filter bank
#define twopi 6.283185f
// set higher if too quiet. set lower if it crackles too much
#define OUT_SCALE 0.000008f // currently value Bruce used. used to scale output
#define TEST_RATIO 1.0f     // used to test higher and lower pitch. same pitch should ouput when set to 1
float dds_phase[N_FREQ];
float dds_last_phase[N_FREQ];
float sine_table[1024];

// for live one shot playback
volatile int live = 0;
volatile uint32_t live_idx = 0;
volatile float live_ratio = 1.0f, live_ratio_locked = 1.0f, live_mean = 2048.0f;
volatile float pot_semis = 0.0f;

volatile int submit_guess = 0;
volatile int instruction_toggle = 0; // 1 = show instructions, 0 = hide instructions
volatile float points_earned = 0;    // Points earned for the current guess
volatile float total_points = 0;     // All successful rounds

// ADDED: Max number of samples a recording can hold in the array
#define MAX_SAMPLES (4 * AUDIO_FS) // 20k * 4 = 40kb in RAM per array --> 4s of audio
#define NUM_SLOTS 2                // [0] raw mic stored in key1, [1] modified stored in key 2

// audio recording, used for playback
static uint16_t audio[NUM_SLOTS][MAX_SAMPLES];       // Store 2 x 40000 samples array with 2s for now, reset to all zeros after restart program
volatile uint32_t recording_length[NUM_SLOTS] = {0}; // Array of the recording lengths of the used keys (when recorded and then played back)
volatile uint32_t recording_idx = 0, play_idx = 0;
volatile int recording = 0;
volatile int play_slot = -1; // -1 indicates in idle mode

// Index and Keycode used to traverse through array
volatile int keycode;

// SPI data
uint16_t DAC_data; // output value

// DAC parameters
//  A-channel, 1x, active
#define DAC_config_chan_A 0b0011000000000000
// B-channel, 1x, active
#define DAC_config_chan_B 0b1011000000000000

// SPI configurations
// #define PIN_MISO 4 (Unused)
#define PIN_CS 5
#define PIN_SCK 6
#define PIN_MOSI 7
#define SPI_PORT spi0

// GPIO for timing the ISR (not being used, changed from 2 to allow easier wiring for YELLOW LED)
#define ISR_GPIO 8

// LED Declarations
#define LED_YELLOW 2
#define LED_GREEN 3
#define LED_RED 4

// Keypad pin configurations
#define BASE_KEYPAD_PIN 9
#define KEYROWS 4
#define NUMKEYS 12

// LED Toggle (to determine if BOOTSEL was loaded efficiently)
#define LED 25

// Globals for the Plot (640x480)
#define LEFT_EDGE 60
#define PLOT_BOTTOM 440
#define PLOT_TOP 40
#define PLOT_WIDTH 500
#define PLOT_HEIGHT (PLOT_BOTTOM - PLOT_TOP)
#define PLOT_MIDDLE (PLOT_TOP + PLOT_HEIGHT / 2)
#define BALL_RADIUS 5

// Globals for Moving User (Potentiometer)
#define ADC_MAX 4095 // Change later
#define ADC_MIN 0    // Change later
volatile int user_pos = PLOT_MIDDLE;
volatile unsigned int adc_val = 0;
volatile unsigned int submitted_adc_val = 0; // When you submit your guess via "submit_guess" going high should record the exact adc value and freeze

// LED Stuff
#define ADC_CENTER_TOLERANCE 50
#define ADC_MIDDLE (ADC_MIN + (ADC_MAX - ADC_MIN) / 2)
#define ADC_RANGE (ADC_MAX - ADC_MIN)

// Actual Answer
volatile float last_semis = 0.0f; // hidden answer
volatile float target = 0.0f;     // Initialized to 0.0f, will be set to a random value between 0.0f and 12.0f (1 octave) when the program starts

// Target Guess Accuracy and Error
#define STRINGIFY(x) #x
#define TO_STRING(x) STRINGIFY(x)
#define ERROR_ALLOWED 0.08f
#define ERROR_ALLOWED_PIXELS 32 // 2 semitone error allowed for a correct guess each way (400 px plot height / 25 total semitones = 16 px per semitone, 1 semitone = 16 px))
// ERROR_ALLOWED = 16px per semitone / 400px plot height = 0.04 = 4% error allowed, so 2 semitones each way for 8% allowed error

// Convert potentiometer ADC counts to semitones
#define ADC_TO_SEMIS(adc) \
    (((float)(adc) - 2048.0f) * (12.0f / 2048.0f))

// Convert the hidden target back to ADC for VGA positioning
#define TARGET_ADC \
    (2048.0f + target * (2048.0f / 12.0f))

// Compare the guess and target in the same units
#define DIFFERENCE_IN_GUESS \
    fabsf(ADC_TO_SEMIS(submitted_adc_val) - target)

// Keep the existing percentage-of-full-range error
#define ERROR (DIFFERENCE_IN_GUESS / 24.0f)

// DSP definitions
// disclaimer from bruce's file
// The Sliding Windowed Infinite Fourier Transform -- with alpha-SWIFT
// Logan L. Grado, Matthew D. Johnson, and Theoden I. Netoff
// Digital Object Identifier 10.1109/MSP.2017.2718039
float F[N_FREQ], dk_rate[N_FREQ], rise_rate[N_FREQ];

// additive parts of swift
float slow_Xr[N_FREQ], fast_Xr[N_FREQ];
float slow_Xi[N_FREQ], fast_Xi[N_FREQ];

// complex phase shift at each freq
float slow_OHMr[N_FREQ], fast_OHMr[N_FREQ];
float slow_OHMi[N_FREQ], fast_OHMi[N_FREQ];

// magnitude approx
// see https://en.wikipedia.org/wiki/Alpha_max_plus_beta_min_algorithm
#define flmin(a, b) (((a) < (b)) ? (a) : (b))
#define flmax(a, b) (((a) > (b)) ? (a) : (b))
float magnitude(float real, float imag)
{
    float mmax, mmin;
    float alpha = 0.89820f;
    float beta = 0.48597f;

    // fabsf for abs val for floats
    mmin = flmin(fabsf(real), fabsf(imag));
    mmax = flmax(fabsf(real), fabsf(imag));

    return flmax(mmax, (mmax * alpha) + (mmin * beta));
}

// from Bruce
static void vocoder_setup(void)
{
    const float fs = (float)AUDIO_FS;
    for (int i = 0; i < N_FREQ; i++)
    {
        // N_FREQ = 48 and start at 90 Hz end at about 4300 Hz
        // 1.085 is for log spacing (resonator center freq) between banks
        // 90 * 1.085^47 is about 90 * 46 = 4150 Hz
        F[i] = (i == 0) ? 90.0f : F[i - 1] * 1.085f;
        // decay ratio of 8.0f
        dk_rate[i] = expf(-1.0f / (8.0f * fs / F[i])); // decay rate. time constant of 8 periods
        // rise time is 0.1f * 8.0f * fs / F[i] where 8.0f is decay ratio
        rise_rate[i] = expf(-1.0f / (0.1f * 8.0f * fs / F[i]));
        float omega = twopi * F[i] / fs;
        slow_OHMr[i] = dk_rate[i] * cosf(omega);
        slow_OHMi[i] = dk_rate[i] * sinf(omega);
        fast_OHMr[i] = rise_rate[i] * cosf(omega);
        fast_OHMi[i] = rise_rate[i] * sinf(omega);
    }
    for (int i = 0; i < 1024; i++)
    {
        sine_table[i] = 1000.0f * sinf(twopi * (float)i / 1024.0f);
    }
}

static void vocoder_reset(void)
{
    // reset before every run so that next clip does not have
    // last clips resonator data
    memset(slow_Xr, 0, sizeof slow_Xr);
    memset(slow_Xi, 0, sizeof slow_Xi);
    memset(fast_Xr, 0, sizeof fast_Xr);
    memset(fast_Xi, 0, sizeof fast_Xi);
    memset(dds_phase, 0, sizeof dds_phase);
    memset(dds_last_phase, 0, sizeof dds_last_phase);
}

static float vocoder_step_through(float x, float ratio)
{
    // converts phase angle to table indexing (1024 entries )
    const float phase_convert = 1023.0f / twopi;
    float sum = 0.0f;
    for (int i = 0; i < N_FREQ; i++)
    {
        float temp; // Used to hold new Xr val until we use old Xr val to compute Xi

        /*
        slow arm and fast arm have complex and real values
        updated as such: new = old * OHM + x (x is for real part only as x is real)
        OHM is the complex multiplier. used to rotate old (consequently also shrinks it a little)
        (Xr + jXi) * (OHMr + jOHMi)
        = Xr*OHMr + j*Xr*OHMi + j*Xi*OHMr + j*j*Xi*OHMi
        = (Xr*OHMr - Xi*OHMi) + j(Xr*OHMi + Xi*OHMr)
          real part             imag part
        */
        temp = (slow_Xr[i] * slow_OHMr[i] - slow_Xi[i] * slow_OHMi[i]) + x;
        slow_Xi[i] = (slow_Xr[i] * slow_OHMi[i] + slow_Xi[i] * slow_OHMr[i]); // using old slow_Xr
        slow_Xr[i] = temp;

        // do the same for fast arm
        temp = (fast_Xr[i] * fast_OHMr[i] - fast_Xi[i] * fast_OHMi[i]) + x;
        fast_Xi[i] = (fast_Xr[i] * fast_OHMi[i] + fast_Xi[i] * fast_OHMr[i]);
        fast_Xr[i] = temp;

        // get Xr and Xi. Use those to get magnitude (making X)
        // using alpha swifts X = Xslow - Xfast
        float real = slow_Xr[i] - fast_Xr[i];
        float imag = slow_Xi[i] - fast_Xi[i];
        float mag = magnitude(real, imag);
        float temp_phase = fmodf(atan2f(imag, real) + twopi, twopi) * phase_convert;
        float dds_phase_diff = (temp_phase >= dds_last_phase[i]) ? temp_phase - dds_last_phase[i] : (1023.0f - dds_last_phase[i] + temp_phase);
        dds_last_phase[i] = temp_phase;
        dds_phase[i] = fmodf(ratio * dds_phase_diff + dds_phase[i], 1023.0f);

        sum += sine_table[(int)dds_phase[i]] * mag;
    }
    return sum;
}

static uint16_t convert_for_DAC(float sum)
{
    // sum * OUT_SCALE scales sum (sum adds 48 sines)
    // OUT_SCALE scales it back down
    // + 2048 centers it to mid scale rather than zero
    float f = sum * OUT_SCALE;
    if (f < -2048.0f)
    {
        f = -2048.0f;
    }
    else if (f > 2047.0f)
    {
        f = 2047.f;
    }
    return (uint16_t)((int)f + 2048);
}

// Max Points
#define MAX_POINTS 1000

// Find the Red User input guess
int user_ball_y(int adc)
{
    // Clamp ADC values to the range
    if (adc < ADC_MIN)
        adc = ADC_MIN;

    if (adc > ADC_MAX)
        adc = ADC_MAX;

    // Define boundaries for the center of the ball
    int min_y = PLOT_TOP;
    int max_y = PLOT_BOTTOM;

    // Map ADC reading to vertical pixel position
    int ball_y = max_y - ((adc - ADC_MIN) * (max_y - min_y)) / (ADC_MAX - ADC_MIN);

    // Ensure the ball remains within the plot
    if (ball_y < min_y)
        ball_y = min_y;

    if (ball_y > max_y)
        ball_y = max_y;

    return ball_y;
}

static char screentext[200];

// Drawing the Plot
void drawPlotOutline()
{
    setTextSize(1);
    setTextColor(WHITE);

    // Plot
    // HLine: (Starting Point from Left (x), Starting Point from Top(y), Length (x), Color)
    // VLine: (Starting Point from Left (x), Starting Point from Top(y), Length (y), Color)

    // Plot Outline
    drawHLine(LEFT_EDGE - 5, PLOT_BOTTOM, PLOT_WIDTH, WHITE);      // Bottom of the Plot
    drawHLine(LEFT_EDGE - 5, PLOT_TOP, PLOT_WIDTH, WHITE);         // Top of the Plot
    drawHLine(LEFT_EDGE - 5, PLOT_MIDDLE, PLOT_WIDTH, WHITE);      // Center of Plot which corr. to YELLOW LED
    drawVLine(LEFT_EDGE, PLOT_TOP, PLOT_BOTTOM - PLOT_TOP, WHITE); // Draw line starting from left and top edges of plot, spanning from top to bottom

    // Plot Side Labels
    sprintf(screentext, "Min"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE - 30, PLOT_BOTTOM - 3);
    writeString(screentext);
    sprintf(screentext, "(-12)"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE - 35, PLOT_BOTTOM + 7);
    writeString(screentext);

    sprintf(screentext, "Input"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE - 40, PLOT_MIDDLE - 3);
    writeString(screentext);
    sprintf(screentext, "(0)"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE - 30, PLOT_MIDDLE + 7);
    writeString(screentext);

    sprintf(screentext, "Max"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE - 30, PLOT_TOP - 3);
    writeString(screentext);
    sprintf(screentext, "(+12)"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE - 35, PLOT_TOP + 7);
    writeString(screentext);

    // Vertical Plot Label
    sprintf(screentext, "S");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE - 50);
    writeString(screentext);
    sprintf(screentext, "E");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE - 40);
    writeString(screentext);
    sprintf(screentext, "M");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE - 30);
    writeString(screentext);
    sprintf(screentext, "I");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE - 20);
    writeString(screentext);
    sprintf(screentext, "T");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE - 10);
    writeString(screentext);
    sprintf(screentext, "O");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE);
    writeString(screentext);
    sprintf(screentext, "N");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE + 10);
    writeString(screentext);
    sprintf(screentext, "E");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE + 20);
    writeString(screentext);
    sprintf(screentext, "S");
    setCursor(LEFT_EDGE - 57, PLOT_MIDDLE + 30);
    writeString(screentext);

    sprintf(screentext, "# Samples");
    setCursor(PLOT_WIDTH + 65, PLOT_BOTTOM - 3);
    writeString(screentext);

    // Plot Title
    // setTextSize(2); If want to make title larger
    sprintf(screentext, "FreqGuessr: Relative Pitch Shifting Guessing Game (Pitch (Semitones) vs. # Input Samples)"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE + 10, PLOT_TOP - 20);
    writeString(screentext);

    // Labels at the Bottom
    // User Guess
    setTextColor(RED);
    float guess_semis = ADC_TO_SEMIS(submit_guess ? submitted_adc_val : adc_val);
    sprintf(screentext, "Your Guess (Semitones): %+.2f", guess_semis);
    // sprintf(screentext, "Your Guess (Semitones): %u", (submit_guess) ? submitted_adc_val : adc_val); // Don't have adc_val defined yet
    setCursor(LEFT_EDGE + 140, PLOT_BOTTOM + 10);
    writeString(screentext);

    // Actual Result
    setTextColor(GREEN);
    if (submit_guess)
        sprintf(screentext, "Actual Shift (Semitones): %.2f", target);
    else
        sprintf(screentext, "Actual Shift (Semitones): ???");
    setCursor(LEFT_EDGE + 140, PLOT_BOTTOM + 20);
    writeString(screentext);

    // Error
    setTextColor(WHITE);
    if (submit_guess)
        sprintf(screentext, "Error (%%): %.2f", ERROR * 100);
    else
        sprintf(screentext, "Error (%%): ???");

    setCursor(LEFT_EDGE + 335, PLOT_BOTTOM + 10);
    writeString(screentext);

    // Points
    setTextColor(WHITE);
    if (submit_guess)
        sprintf(screentext, "Points: %.2f", points_earned);
    else
        sprintf(screentext, "Points: ???");
    setCursor(LEFT_EDGE + 335, PLOT_BOTTOM + 20);
    writeString(screentext);

    // Total Score (persists across successful rounds)
    setTextColor(WHITE);
    // sprintf(screentext, "Total Score: %.2f", total_points);
    if (submit_guess && ERROR > ERROR_ALLOWED)
        sprintf(screentext, "Final Score: %.2f", total_points);
    else
        sprintf(screentext, "Total Score: %.2f", total_points);
    setCursor(LEFT_EDGE + 440, PLOT_BOTTOM + 20);
    writeString(screentext);

    // Plot Outline
    drawHLine(LEFT_EDGE + 435, PLOT_BOTTOM + 15, 130, WHITE); // Bottom of the Plot
    drawHLine(LEFT_EDGE + 435, PLOT_BOTTOM + 30, 130, WHITE); // Top of the Plot
    drawVLine(LEFT_EDGE + 435, PLOT_BOTTOM + 15, 15, WHITE);  // Center of Plot which corr. to YELLOW LED
    drawVLine(LEFT_EDGE + 565, PLOT_BOTTOM + 15, 16, WHITE);  // Draw line starting from left and top edges of plot, spanning from top to bottom

    // Instructions
    //  Instruction Info
    setTextColor(WHITE);
    sprintf(screentext, "Need Help?: Hit 8"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE + 5, PLOT_BOTTOM + 10);
    writeString(screentext);

    // Instruction Toggle
    setTextColor(WHITE);
    sprintf(screentext, "Instructions: %s", instruction_toggle ? "ON" : "OFF"); // Add a comma for what the input is after A-SWIFT
    setCursor(LEFT_EDGE + 5, PLOT_BOTTOM + 20);
    writeString(screentext);

    // Result Lines
    if (submit_guess)
    {
        // Convert ADC value to VGA pixel coordinate (MAY NEED TO CHANGE THIS WITH ADC LOGIC)
        int guess_y = user_ball_y(submitted_adc_val);
        int target_y = user_ball_y((int)TARGET_ADC);

        int top_bound = target_y - ERROR_ALLOWED_PIXELS;
        int bottom_bound = target_y + ERROR_ALLOWED_PIXELS;

        // Clamp the error bars to the plot boundaries
        if (top_bound < PLOT_TOP)
        {
            top_bound = PLOT_TOP;
        }
        if (bottom_bound > PLOT_BOTTOM)
        {
            bottom_bound = PLOT_BOTTOM;
        }

        drawHLine(LEFT_EDGE, guess_y, PLOT_WIDTH, RED);    // User
        drawHLine(LEFT_EDGE, target_y, PLOT_WIDTH, GREEN); // Actual

        // Your guess and actual result
        setTextColor(RED);
        sprintf(screentext, "Guessed"); // Guessed
        setCursor(LEFT_EDGE - 50, guess_y);
        writeString(screentext);
        setTextColor(GREEN);
        sprintf(screentext, "Actual"); // Actual
        setCursor(LEFT_EDGE - 45, target_y);
        writeString(screentext);

        // Error Bars
        drawHLine(LEFT_EDGE, top_bound, PLOT_WIDTH, WHITE);    // Top Error Bar
        drawHLine(LEFT_EDGE, bottom_bound, PLOT_WIDTH, WHITE); // Bottom Error Bar

        for (int i = 1; i < 100; i++)
        {
            drawHLine(LEFT_EDGE - 5 + (10 * i), top_bound, 5, BLACK);    // Top Error Bar
            drawHLine(LEFT_EDGE - 5 + (10 * i), bottom_bound, 5, BLACK); // Bottom Error Bar
        }

        // Error Text
        setTextColor(WHITE);
        sprintf(screentext, "Error Max"); // Top Error Bar
        setCursor(PLOT_WIDTH + 65, top_bound - 3);
        writeString(screentext);
        sprintf(screentext, "Error Min"); // Bottom Error Bar
        setCursor(PLOT_WIDTH + 65, bottom_bound - 3);
        writeString(screentext);

        // Next Round/Reset
        setTextColor(WHITE);
        if (ERROR <= ERROR_ALLOWED)
            sprintf(screentext, "Next Round: Press 5");
        else
            sprintf(screentext, "To Restart: Press 5");
        setCursor(LEFT_EDGE + 5, PLOT_BOTTOM + 30);
        writeString(screentext);
    }

    // Instructions
    if (instruction_toggle)
    {
        fillRect(LEFT_EDGE + 5, PLOT_TOP + 5, PLOT_WIDTH + 65, PLOT_HEIGHT - 190, WHITE); // Clear the area for instructions
        // drawHLine(LEFT_EDGE + 5, PLOT_TOP + 5, PLOT_WIDTH + 65, WHITE);                 // Top
        // drawHLine(LEFT_EDGE + 5, PLOT_TOP + 205, PLOT_WIDTH + 65, WHITE);               // Bottom
        // drawVLine(LEFT_EDGE + 5, PLOT_TOP + 5, PLOT_HEIGHT - 200, WHITE);               // Left
        // drawVLine(LEFT_EDGE + PLOT_WIDTH + 70, PLOT_TOP + 5, PLOT_HEIGHT - 199, WHITE); // Right

        setTextColor(BLACK);
        sprintf(screentext, "Steps:");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 390);
        writeString(screentext);

        sprintf(screentext, "Your goal is to guess the frequency we have modulated your voice recording to.");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 380);
        writeString(screentext);

        sprintf(screentext, "1. Press * to start a recording and press and hold 1 to record. Release 1 to stop recording.");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 360);
        writeString(screentext);

        sprintf(screentext, "2. Move the potentiometer to adjust your guess (indicated by the red ball).");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 350);
        writeString(screentext);

        sprintf(screentext, " - As a reference your inputed voice lies at the midpoint of the plot.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 340);
        writeString(screentext);

        sprintf(screentext, " - The yellow LED will light up when you are at the midpoint.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 330);
        writeString(screentext);

        sprintf(screentext, "3. Press # to lock in your guess.");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 320);
        writeString(screentext);

        sprintf(screentext, "4. Once guessed, your frequency guess and the actual frequency will be displayed with error.");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 310);
        writeString(screentext);

        sprintf(screentext, " - Your guess will be displayed in red, and the actual frequency will be in green.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 300);
        writeString(screentext);

        setTextColor(GREEN);
        sprintf(screentext, " - If you are within the error bounds, the green LED will light up.");
        setCursor(LEFT_EDGE + 25, PLOT_BOTTOM - 290);
        writeString(screentext);

        setTextColor(RED);
        sprintf(screentext, " - If you are not, the red LED will light up.");
        setCursor(LEFT_EDGE + 25, PLOT_BOTTOM - 280);
        writeString(screentext);

        setTextColor(BLACK);
        sprintf(screentext, "5. Press 5 to either continue (right guess) or start the game over (wrong guess).");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 270);
        writeString(screentext);

        sprintf(screentext, "Additional Controls");
        setCursor(LEFT_EDGE + 10, PLOT_BOTTOM - 250);
        writeString(screentext);

        sprintf(screentext, " - Press 1: Will playback your input recording.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 240);
        writeString(screentext);

        sprintf(screentext, " - Press 2: Will play the sample sound.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 230);
        writeString(screentext);

        sprintf(screentext, " - Press 3: Will play the current modulated sound at the frequency the potentiometer is at.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 220);
        writeString(screentext);

        setTextColor(RED);
        sprintf(screentext, " - Use this wisely! You only get one use of this per round.");
        setCursor(LEFT_EDGE + 25, PLOT_BOTTOM - 210);
        writeString(screentext);

        setTextColor(BLACK);
        sprintf(screentext, " - Press 8: In case you need the instructions again.");
        setCursor(LEFT_EDGE + 20, PLOT_BOTTOM - 200);
        writeString(screentext);

        setTextColor(WHITE);
    }

    // Draw the Circle to indicate User Guess that goes along the y-axis
    fillCircle(LEFT_EDGE, user_pos, BALL_RADIUS, RED); // Draw a ball at the center of the plot
}

static PT_THREAD(protothread_draw(struct pt *pt))
{
    PT_BEGIN(pt);

    drawPlotOutline();
    // copy_buffer_to_other();

    while (1)
    {
        PT_YIELD_UNTIL(pt, draw_start_signal());
        // gpio_put(15, !gpio_get(15));

        clearLowFrame(0, BLACK);
        drawPlotOutline();
    }

    PT_END(pt);
}

unsigned int keycodes[NUMKEYS] = {0x57, 0x6E, 0x5E, 0x3E, 0x6D,
                                  0x5D, 0x3D, 0x6B, 0x5B, 0x3B,
                                  0x67, 0x37};
unsigned int scancodes[KEYROWS] = {0xE, 0xD, 0xB, 0x7};
unsigned int button = 0x70;

char keytext[40];
int prev_key = 0;

// ADDED in names for states for readability
typedef enum
{
    STATE_NOT_PRESSED,      // 0
    STATE_MAYBE_PRESSED,    // 1
    STATE_PRESSED,          // 2
    STATE_MAYBE_NOT_PRESSED // 3
} state_keypad;

// Adding a function that does the scanning so we can just worry about the state machine in the p-thread (just call)
// This function will return the keycode of the pressed button or -1 if invalid/no-press, make void since no input params

int scan_keypad(void)
{
    int i;
    uint32_t keypad;

    // Scan the keypad!
    for (i = 0; i < KEYROWS; i++)
    {
        // Set a row high
        gpio_put_masked((0xF << BASE_KEYPAD_PIN), (scancodes[i] << BASE_KEYPAD_PIN));
        sleep_us(1); // Small delay required

        // Read the keycode
        keypad = ((gpio_get_all() >> BASE_KEYPAD_PIN) & 0x7F);

        // Break if button(s) are pressed
        if ((~keypad) & button)
            break;
    }
    // If we found a button . . . (EDITED)
    if ((~keypad) & button)
    {
        // Look for a valid keycode.
        for (i = 0; i < NUMKEYS; i++)
        {
            if (keypad == keycodes[i])
            {
                return i; // Return the keycode of the pressed button
            }
        }
    }
    return -1; // Return -1 if no valid keycode is found
}

static void audio_irq(void)
{
    static uint16_t out = 2048; // middle produces no sound from mic

    hw_clear_bits(&timer_hw->intr, 1u << AUDIO_ALARM_NUM);
    timer_hw->alarm[AUDIO_ALARM_NUM] = timer_hw->timerawl + AUDIO_DELAY;

    if (recording)
    {
        if (recording_idx < MAX_SAMPLES)
            audio[0][recording_idx++] = adc_read();
        out = 2048;
    }
    else if (play_slot >= 0)
    {
        if (play_idx < recording_length[play_slot])
            out = audio[play_slot][play_idx++];
        else
        {
            play_slot = -1;
            out = 2048;
        }
    }
    else
    {
        out = 2048;
    }

    DAC_data = DAC_config_chan_A | (out & 0x0fff);
    spi_write16_blocking(SPI_PORT, &DAC_data, 1);
}

static void audio_alarm_setup(void)
{
    hw_set_bits(&timer_hw->inte, 1u << AUDIO_ALARM_NUM);
    irq_set_exclusive_handler(AUDIO_ALARM_IRQ, audio_irq);
    irq_set_enabled(AUDIO_ALARM_IRQ, true);
    timer_hw->alarm[AUDIO_ALARM_NUM] = timer_hw->timerawl + AUDIO_DELAY;
}

static float pick_shift_ratio(void)
{
    float semis = 3.0f + (float)(get_rand_32() % 700) / 100.0f; // 3.00 to 9.99
    if (get_rand_32() & 1)
        semis = -semis; // up or down
    last_semis = semis;
    target = last_semis; // Updates the actual answer
    return powf(2.0f, semis / 12.0f);
}

static void process_recording(float ratio)
{
    uint32_t n = recording_length[0];
    uint32_t t0 = time_us_32();
    float mean = 0.0f;
    for (uint32_t i = 0; i < n; i++)
        mean += audio[0][i];
    mean = n ? mean / (float)n : 2048.0f;

    vocoder_reset();
    for (uint32_t s = 0; s < n; s++)
    {
        float x = (float)audio[0][s];
        mean = 0.98f * mean + 0.02f * x;
        audio[1][s] = convert_for_DAC(vocoder_step_through(x - mean, ratio));
    }
    recording_length[1] = n; // last
    printf("processed %lu samples in %lu us, ratio %.3f\n",
           (unsigned long)n, (unsigned long)(time_us_32() - t0), ratio);
}

// Core 1 Function: Wait for DSP work, process it, and signal completion
static void core1_main(void)
{
    while (1)
    {
        // Sleep until Core 0 requests processing
        sem_acquire_blocking(&dsp_start_sem);

        // Read the requested pitch-shift ratio
        float ratio = dsp_requested_ratio;

        // Heavy alpha-SWIFT processing happens on Core 1
        process_recording(ratio);

        // Tell Core 0 that audio[1] is ready
        sem_release(&dsp_done_sem);
    }
}

// Helper for Core 1
// Called on Core 0 to request a processed recording
static void request_dsp_job(float ratio, int mode)
{
    // Do not overwrite audio data during another job or recording
    if (dsp_busy || recording || recording_length[0] == 0)
        return;

    // Stop existing processed playback before overwriting audio[1]
    play_slot = -1;

    // Invalidate the old processed buffer
    recording_length[1] = 0;
    dsp_prepared_mode = DSP_NONE;

    // Prepare the new job
    dsp_requested_ratio = ratio;
    dsp_requested_mode = mode;
    dsp_busy = 1;

    // Wake Core 1
    sem_release(&dsp_start_sem);
}

// Toggle Thread
static PT_THREAD(protothread_toggle25(struct pt *pt))
{
    PT_BEGIN(pt);

    // static unsigned int adc_val;

    // More defined variables (added in)
    static state_keypad state = STATE_NOT_PRESSED; // Begin in the NOT_PRESSED state and reset to it
    static int possible = -1;                      // Variable to hold the last valid keycode

    // Recording Variables
    static int record_rdy = 0;   // Set high if press asterisk so on next cycle, can see if previous cycle was asterisk
    static int record_flg = 0;   // Ready to enter record mode (set high if record rdy (* is prev hit) and current key is 1-9 (STATE_PRESSED))
    static int record_key = -1;  // Can use keycode but for readability/access outside STATE_PRESSED, can store the value of the key
    static int record_index = 0; // Current index to record at (should increment with sampling rate) and store only freq

    // Playback Variables
    static int playback_key = -1;  // Need to access outside of the loop (in ISR), can store the value of the key
    static int playback_index = 0; // Current index to playback at (should increment with sampling rate)

    static int one_time_guess_flg = 1; // Flag to ensure the guess is only submitted once per round

    while (1)
    {
        // Check whether Core 1 finished processing
        if (sem_try_acquire(&dsp_done_sem))
        {
            // Remember which version is stored in audio[1]
            dsp_prepared_mode = dsp_requested_mode;
            dsp_busy = 0;

            // Begin playback of the completed processed recording
            play_idx = 0;
            play_slot = 1;
        }

        // toggle gpio 25
        gpio_put(LED_PIN, !gpio_get(LED_PIN));

        // Read the ADC only if not recording
        if (!recording)
        {
            adc_select_input(0);                                    // switch to potentiometer
            adc_val = adc_read();                                   // grab reading for graph
            static float pot_smooth = 2048.0f;                      // add to the thread's statics
            pot_smooth = 0.9f * pot_smooth + 0.1f * (float)adc_val; // low pass filter it
            pot_semis = (pot_smooth - 2048.0f) * (12.0f / 2048.0f); // converts to semitones
            live_ratio = powf(2.0f, pot_semis / 12.0f);
            adc_select_input(1); // switch back to mic
        }
        user_pos = user_ball_y(submit_guess ? submitted_adc_val : adc_val); // Updates the user's vertical position on VGA

        // Call the keypad scan funtion
        // FSM ADDED FOR KEYPAD
        keycode = scan_keypad();
        // printf("\nScanned Key: %d, | Old (Current) State: %d", keycode, state); // To confirm scan_keypad outputs and current state of FSM

        switch (state)
        {
        case STATE_NOT_PRESSED:
            if (keycode == -1)
            {
                state = STATE_NOT_PRESSED; // Still not pressed, stay in NOT_PRESSED state
            }
            else if (keycode != -1)
            {
                state = STATE_MAYBE_PRESSED; // Potentially pressed but not sure yet, go to MAYBE_PRESSED state
                possible = keycode;          // Update the possible keycode (not sure if bounce input yet) to be the input
            }
            break; // Default break for the NOT_PRESSED state (should thorhetically never get here)

        case STATE_MAYBE_PRESSED:
            if (keycode == possible)
            {
                // ENTER/READY FOR RECORD MODE (PRESS * (10)) SET UP LOGIC
                if (keycode == 10)
                {
                    if (!dsp_busy)
                    {
                        record_rdy = 1;
                        play_slot = -1;
                    }
                    else
                    {
                        record_rdy = 0;
                    }
                }

                // ENTER RECORD MODE LOGIC
                else if ((keycode == 1) && record_rdy && !dsp_busy) // only record on key1
                {
                    record_flg = 1; // Set record flag high to enter record mode in STATE_PRESSED
                    recording_idx = 0;
                    recording_length[1] = 0; // old length is now invalid
                    recording = 1;
                }
                // INSTRUCTIONS
                else if (keycode == 8)
                {
                    instruction_toggle = !instruction_toggle; // Toggle the instruction display
                }
                // SUBMIT GUESS
                else if (keycode == 11)
                {
                    if (!submit_guess && !dsp_busy && !recording && recording_length[0] > 0)
                    {
                        // Freeze the current potentiometer position
                        submitted_adc_val = adc_val;

                        // Calculate points using the frozen guess
                        points_earned = (ERROR <= ERROR_ALLOWED) ? (1.0f - (ERROR / ERROR_ALLOWED)) * MAX_POINTS : 0.0f;

                        // Add points only if the guess is correct
                        if (ERROR <= ERROR_ALLOWED)
                        {
                            total_points += points_earned;
                        }

                        // Lock the guess and reveal the answer
                        submit_guess = 1;

                        one_time_guess_flg = 1; // Set the flag high in case of the next round
                    }

                    record_rdy = 0;
                }

                else if (record_rdy)
                {
                    record_rdy = 0; // any other key press cancels record mode
                }

                // KEY 5: Next round if correct, restart if incorrect
                else if (keycode == 5)
                {
                    // 5 only works after a submitted guess
                    if (submit_guess && !dsp_busy && !recording)
                    {
                        // IMPORTANT: Check the old answer before generating a new one
                        int correct_guess = (ERROR <= ERROR_ALLOWED);

                        if (correct_guess && recording_length[0] > 0)
                        {
                            // SUCCESS: Keep total score and original recording

                            // Reset current round's guess state
                            submit_guess = 0;
                            submitted_adc_val = 0;
                            points_earned = 0.0f;

                            // Generate a NEW random pitch shift
                            // This also updates target
                            random_ratio = pick_shift_ratio();

                            // Reprocess the SAME raw recording on Core 1
                            // audio[0] stays unchanged; audio[1] is rewritten
                            request_dsp_job(random_ratio, DSP_RANDOM);
                        }
                        else
                        {
                            // FAILURE: Return to the beginning of the game

                            // Stop audio playback
                            play_slot = -1;
                            play_idx = 0;

                            // Invalidate previous recordings
                            recording_length[0] = 0;
                            recording_length[1] = 0;
                            recording_idx = 0;
                            dsp_prepared_mode = DSP_NONE;

                            // Reset the score and guess
                            submit_guess = 0;
                            submitted_adc_val = 0;
                            points_earned = 0.0f;
                            total_points = 0.0f;

                            // Reset hidden target
                            target = 0.0f;
                            last_semis = 0.0f;
                            random_ratio = 1.0f;

                            // Player must make a new recording
                        }
                    }

                    record_rdy = 0;
                }

                state = STATE_PRESSED; // Stable press confirmed, got to PRESSED state
            }

            else if (keycode != possible)
            {
                state = STATE_NOT_PRESSED; // False alarm, go back to NOT_PRESSED state (no press/invalid)
                possible = -1;             // Reset possible back to -1 (invalid/unstable press)
            }
            break; // Default break for the NOT_PRESSED state (should thorhetically never get here)

        case STATE_PRESSED:
            if (keycode == possible)
            {
                state = STATE_PRESSED; // Still being held
            }
            else if (keycode != possible)
            {
                state = STATE_MAYBE_NOT_PRESSED; // Potentially released but not sure yet, go to MAYBE_NOT_PRESSED state
            }
            break; // Default break for the NOT_PRESSED state (should thorhetically never get here)

        case STATE_MAYBE_NOT_PRESSED:
            if (keycode == possible)
            {
                state = STATE_PRESSED; // False alarm, go back to PRESSED state (still being held)
            }
            else if (keycode != possible)
            {
                if (record_flg)
                {
                    recording = 0; // ISR stops recording from mic
                    recording_length[0] = recording_idx;
                    recording_length[1] = 0;
                    // float r = pick_shift_ratio(); // random to use after finished testing
                    // process_recording(r);         // replace TEST_RATIO when it works
                    // Choose the random pitch shift, but don't process on Core 0
                    random_ratio = pick_shift_ratio();
                    dsp_prepared_mode = DSP_NONE;

                    record_flg = 0; // Reset the flag
                    record_rdy = 0; // Reset the flag
                }

                // KEY 1: Play original voice
                else if ((possible == 1) &&
                         !record_rdy &&
                         (recording_length[0] > 0))
                {
                    play_idx = 0;
                    play_slot = 0;
                }

                // KEY 2: Play randomly pitch-shifted voice
                else if ((possible == 2) &&
                         !record_rdy &&
                         (recording_length[0] > 0) &&
                         !dsp_busy)
                {
                    if ((dsp_prepared_mode == DSP_RANDOM) &&
                        (recording_length[1] > 0))
                    {
                        // Random version already prepared
                        play_idx = 0;
                        play_slot = 1;
                    }
                    else
                    {
                        // Core 1 must generate the random version
                        request_dsp_job(random_ratio, DSP_RANDOM);
                    }
                }

                // KEY 3: Preview voice at user's guessed pitch
                else if ((possible == 3) && !record_rdy && (recording_length[0] > 0) && !dsp_busy && one_time_guess_flg == 1)
                {
                    // Capture the current potentiometer pitch ratio
                    float guess_ratio = live_ratio;

                    // Core 1 generates the preview and playback follows
                    request_dsp_job(guess_ratio, DSP_PREVIEW);

                    one_time_guess_flg = 0; // Reset the flag
                }

                state = STATE_NOT_PRESSED; // Stable release confirmed, go back to NOT_PRESSED state
                possible = -1;             // Reset possible back to -1 (invalid/unstable press)
            }
            break; // Default break for the NOT_PRESSED state (should thorhetically never get here)
        }

        PT_YIELD_usec(10000);

    } // END WHILE(1)
    // every thread ends with PT_END(pt);
    PT_END(pt);
} // end blink thread

// Protothread for LED Logic
static PT_THREAD(protothread_LED(struct pt *pt))
{
    PT_BEGIN(pt);

    while (1)
    {
        // YELLOW LED: Potentiometer is centered
        if (!submit_guess && abs((int)adc_val - ADC_MIDDLE) <= ADC_CENTER_TOLERANCE) // If the absval of the actual ADC value is witihin +/- 50 off still turn on (as ADC reading flickers)
        {
            gpio_put(LED_YELLOW, 1); // Set the LED high
        }
        else
        {
            gpio_put(LED_YELLOW, 0); // Otherwise shut it off
        }

        // GREEN/RED test for now (REPLACE)
        if (submit_guess && (ERROR <= ERROR_ALLOWED))
        {
            gpio_put(LED_GREEN, 1);  // Set the LED high
            gpio_put(LED_RED, 0);    // Otherwise shut it off
            gpio_put(LED_YELLOW, 0); // Otherwise shut it off
        }
        else if (submit_guess && (ERROR > ERROR_ALLOWED))
        {
            gpio_put(LED_RED, 1);    // Otherwise shut it off
            gpio_put(LED_YELLOW, 0); // Otherwise shut it off
            gpio_put(LED_GREEN, 0);  // Otherwise shut it off
        }
        else
        {
            gpio_put(LED_RED, 0);   // Otherwise shut it off
            gpio_put(LED_GREEN, 0); // Set the LED high
        }

        // RED and GREEN LEDs: If within a certain amount of error
        // Access the error (make it global) then if guessed - actual / actual * 100 is above 5% -> RED, else GREEN

        PT_YIELD_usec(10000);
    }

    PT_END(pt);
}

int main()
{
    // Overclock (FROM KEYPAD)
    // set_sys_clock_khz(150000, true);

    // Set given voltage higher to overclock and the actual clock (UPDATE hysnc, vsync, rgb pios)
    vreg_set_voltage(VREG_VOLTAGE_1_30);
    set_sys_clock_khz(300000, false);
    initVGA();

    // Initialize stdio
    stdio_init_all();
    printf("Hello, DAC!\n");

    // Setup the ADC
    adc_init();
    adc_gpio_init(ADC_PIN_POTENTIOMETER);
    adc_gpio_init(ADC_PIN_MICROPHONE);
    adc_select_input(1); // start with mic
    // need adc_run(1) somewhere
    // results go into adc_hw->result

    // set up LED gpio 25
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, true);

    // Initialize Yellow LED
    gpio_init(LED_YELLOW);
    gpio_set_dir(LED_YELLOW, GPIO_OUT);
    gpio_put(LED_YELLOW, 0);

    // Initialize Green LED
    gpio_init(LED_GREEN);
    gpio_set_dir(LED_GREEN, GPIO_OUT);
    gpio_put(LED_GREEN, 0);

    // Initialize Red LED
    gpio_init(LED_RED);
    gpio_set_dir(LED_RED, GPIO_OUT);
    gpio_put(LED_RED, 0);

    ////////////////// KEYPAD INITS ///////////////////////
    // Initialize the keypad GPIO's
    gpio_init_mask((0x7F << BASE_KEYPAD_PIN));
    gpio_set_dir((BASE_KEYPAD_PIN + 4), GPIO_IN);
    gpio_set_dir((BASE_KEYPAD_PIN + 5), GPIO_IN);
    gpio_set_dir((BASE_KEYPAD_PIN + 6), GPIO_IN);
    // Set row-pins to output
    gpio_set_dir_out_masked((0xF << BASE_KEYPAD_PIN));
    // Set all output pins to low
    gpio_put_masked((0xF << BASE_KEYPAD_PIN), (0xF << BASE_KEYPAD_PIN));
    // Turn on pulldown resistors for column pins (on by default)
    gpio_pull_up((BASE_KEYPAD_PIN + 4));
    gpio_pull_up((BASE_KEYPAD_PIN + 5));
    gpio_pull_up((BASE_KEYPAD_PIN + 6));

    // Initialize SPI channel (channel, baud rate set to 20MHz)
    spi_init(SPI_PORT, 20000000);
    // Format (channel, data bits per transfer, polarity, phase, order)
    spi_set_format(SPI_PORT, 16, 0, 0, 0);

    // Setup the ISR-timing GPIO
    gpio_init(ISR_GPIO);
    gpio_set_dir(ISR_GPIO, GPIO_OUT);
    gpio_put(ISR_GPIO, 0);

    // Map SPI signals to GPIO ports
    // gpio_set_function(PIN_MISO, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_CS, GPIO_FUNC_SPI);

    vocoder_setup();
    audio_alarm_setup();

    // Sempahores for Core 1 to handle some of the processing
    sem_init(&dsp_start_sem, 0, 1);
    sem_init(&dsp_done_sem, 0, 1);

    // Launch the Core 1 DSP worker
    multicore_launch_core1(core1_main);

    // === config threads ========================
    pt_add_thread(protothread_toggle25);
    pt_add_thread(protothread_draw);
    pt_add_thread(protothread_LED);

    // === initalize the scheduler ===============
    pt_schedule_start;

    // Nothing happening here
    while (1)
    {
    }
    return 0;
}

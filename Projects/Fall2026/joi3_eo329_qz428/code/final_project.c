/**
 * This code used portions of sample code from V. Hunter Adams (vha3@cornell.edu) 
 * https://github.com/vha3/Hunter-Adams-RP2040-Demos
 * 
 * Chizbel Oham (eo329@cornell.edu)
 * Gesture-Controlled Synthesizer Glove: 
 * It features pitch/volume control using an IMU, flex-sensor gestures, 
 * recording/playback, scale snapping, and a formant vowel filter.
 * 
 * HARDWARE CONNECTIONS 
 * - GPIO5/6/7 → DAC CS/SCK/MOSI
 * - GPIO8/9 → IMU SDA/SCL
 * - GPIO13 → IMU power
 * - GPIO15 → Button
 * - GPIO26/27/28 → Index/Middle/Ring finger flex sensors
 * - GPIO2 → ISR timing
 * - GPIO23 → SMPS mode
 */


// Include standard libraries
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
// Include PICO libraries
#include "pico/stdlib.h"
// Include hardware libraries
#include "hardware/pwm.h"
#include "hardware/irq.h"
#include "hardware/adc.h"
#include "hardware/i2c.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"
// Include custom libraries
#include "mpu6050.h"
#include "pt_cornell_rp2040_v1_4.h"

//// Includes from DDS code: //////////////////////
#include "hardware/spi.h" 

// Use GPIO13 for IMU power cycle:
#define power_IMU 13

// Arrays in which raw measurements will be stored
fix15 acceleration[3], gyro[3];

// Some paramters for PWM 
#define WRAPVAL 6000 
#define CLKDIV  25.0 
uint slice_num ;

#define ALPHA 0.9 // For low-passing ax and az.

volatile float comp_angle; // Complementary angle for pitch change using wrist roll.
volatile float volume_comp_angle; // The complementary angle for volume control which is based on the y-component of the accelerometer and x-component of the gyroscope.
volatile float theta; 
volatile float volume; 

// Initialise the filtered components to the values they would have when the IMU is flat and stationary.
volatile float az_filtered = 1.0f;
volatile float ax_filtered = 0.0f;
volatile float ay_filtered = 0.0f;

// Interrupt service routine
void on_pwm_wrap() {
    float y_gyro_angle_delta;
    float x_gyro_angle_delta;
    float accel_angle;
    float volume_accel_angle;

    // Clear the interrupt flag that brought us here
    pwm_clear_irq(pwm_gpio_to_slice_num(5));

    // Read the IMU
    mpu6050_read_raw(acceleration, gyro);

    // Complementary Filter for Pitch Control:
    // Get the x and z components of the accelerometer:
    float ax_float = fix2float15(acceleration[0]);
    float az_float = fix2float15(acceleration[2]); 

    // Lowpass ax and az before atan: fout[n] = (ALPHA * fout[n - 1]) + ((1 - ALPHA) * input))
    ax_filtered = (ALPHA*ax_filtered) + ((1-ALPHA)*ax_float);
    az_filtered = (ALPHA*az_filtered) + ((1-ALPHA)*az_float);

    // Get the y component of the gyroscope:
    float gy_float = fix2float15(gyro[1]);
    // Gyro angle delta = gyro measurement * delta_t
    float delta_t = 0.001; // seconds
    y_gyro_angle_delta = -gy_float*delta_t; // Positive angle change occurs when rotating about the -y axis, hence the negative sign.
    // Acceleration angle = atan(ax/az) * 180/pi
    accel_angle = atan2f(ax_filtered, az_filtered)*(180.0f/M_PI);
    // Comp angle = ((comp_angle + gyro_angle_delta)*0.999) + (accel_angle*0.001)
    comp_angle = ((comp_angle+y_gyro_angle_delta)*0.999f) + (accel_angle*0.001f);
    // Gyro weight = 0.999 -> High passes gyro guess to trust over short term.
    // Accelerometer weigth = 0.001 -> Low passes accelerometer guess to trust over long term.
    theta = comp_angle;
    // We initially clamped theta to [-90, 90] degrees, but the wrist only really rotates comfortably from [-60, 60],
    // so we changed the range to that.
    if (theta < -60.0f){
        theta = -60.0f;
    }
    else if (theta > 60.0f){
        theta = 60.0f;
    }

    // Complementary Filter for Volume Control:
    // Get the y component of the accelerometer:
    float ay_float = fix2float15(acceleration[1]);

    // Lowpass ay before atan: fout[n] = (ALPHA * fout[n - 1]) + ((1 - ALPHA) * input))
    ay_filtered = (ALPHA*ay_filtered) + ((1-ALPHA)*ay_float);

    // Get the x component of the gyroscope:
    float gx_float = fix2float15(gyro[0]);
    // Gyro angle delta = gyro measurement * delta_t
    x_gyro_angle_delta = gx_float*delta_t; // Positive volume change occurs when rotating about the +x axis.
    // Acceleration angle = atan(ay/az) * 180/pi
    volume_accel_angle = atan2f(ay_filtered, az_filtered)*(180.0f/M_PI);
    // Comp angle = ((comp_angle + gyro_angle_delta)*0.999) + (accel_angle*0.001)
    volume_comp_angle = ((volume_comp_angle+x_gyro_angle_delta)*0.999f) + (volume_accel_angle*0.001f);
    volume = volume_comp_angle;
    // Clamp to comfortable range of [-30, 30] degrees for volume control.
    if (volume < -30.0f){
        volume = -30.0f;
    }
    else if (volume > 30.0f){
        volume = 30.0f;
    }
}

/////////////////////  DDS Code: ///////////////////////////////////////////////
// Low-level alarm infrastructure we'll be using 
#define ALARM_NUM 0 
#define ALARM_IRQ timer_hardware_alarm_get_irq_num(timer_hw, ALARM_NUM) 

//DDS parameters 
#define two32 4294967296.0 // 2^32 
#define Fs 50000 // 50 kHz sample rate 
#define DELAY 20 // 1/Fs (in microseconds) 

// Formant filter variables:
#define FORMANT_Q 8.0f // Quality factor, determines the filter's sharpness: higher = narrower and more resonant.
#define VOWEL_BUTTON 15 // GPIO 15 to cycle through the vowels in order in formant mode, or through the pitch style in pure tone mode. One second hold toggles between modes.
#define SWEEP_RATE 0.08f // Move 8% towards the next vowel every loop. At 10ms per loop that means ~125 ms to get to the next vowel and ~0.6s for a full sweep.
volatile bool formant = false; // Flag to indicate if the formant filter is on or off.
volatile float f1_b0, f1_b1, f1_b2, f1_a1, f1_a2; // Bandpass filter 1's coefficients for the first formant filter after they are divided by a0.
volatile float f2_b0, f2_b1, f2_b2, f2_a1, f2_a2; // Bandpass filter 2's coefficients for the second formant filter after they are divided by a0.
// For the vowels "ah", "eh", "ee", "oh", "oo":
volatile int vowel = 0; // Flag to indicate which vowel is currently selected starting at "ah".
const float F1_freqs[5] = {800.0f, 400.0f, 270.0f, 570.0f, 250.0f}; // Resonant frequencies for the first formant filter in Hz.
const float F2_freqs[5] = {1150.0f, 2000.0f, 2300.0f, 840.0f, 650.0f}; // For the second formant filter.
const float F2_levels[5] = {0.5f, 0.7f, 1.0f, 0.4f, 0.6f}; // Strength of second formant filter for each vowel to get more accurate sounds. 
volatile float f2_level = 0.5f; // Give a starting value. 
// The DDS units: 
volatile unsigned int phase_accum_main; // accumulator for the main DDS 
volatile unsigned int phase_incr_main; 

// For Volume:
volatile float volume_scale = 1.0;

// For pitch:
// The core frequency range for everyday human interactions is 250 Hz - 4000 Hz, 
// but ears are most sensitive between 2000 Hz - 5000 Hz, so we want to keep the range between ~250 - 2000 Hz.
// Concert pitch is 440 Hz (A4), so we can get two octaves that stay in our desired range starting with this pitch.
// To get more of a range we start at 220 Hz instead, which allows us three octaves.
volatile float f_min = 220; // Frequency range in pure tone mode is [220 Hz, 1760 Hz] and [110 Hz, 880 Hz] in formant mode.
volatile float octaves = 3.0;
volatile int pitch_mode = 0; // 0 = smooth pitch, 1 = A natural minor, 2 = A minor pentatonic.
const int natural_minor_scale[8] = {0, 2, 3, 5, 7, 8, 10, 12}; // A natural minor scale (A, B, C, D, E, F, G, A).
const int pentatonic_scale[6] = {0, 3, 5, 7, 10, 12}; // A minor pentatonic scale (A, C, D, E, G, A). Each note's distance in semitones above A (f_min) within one octave.
const int *scale = natural_minor_scale; // Pointer to the current scale array starting with the natural minor scale.
int scale_len = 8; // Length of the starting scale array.

// ADC parameters 
#define LED_PIN 25 
#define ADC_INDEX 26 
#define ADC_MIDDLE 27 
#define ADC_RING 28 
#define ADC_INDEX_CHAN 0 
#define ADC_MIDDLE_CHAN 1 
#define ADC_RING_CHAN 2 

// Tone constants
#define INDEX_BENT 2000 // 2350 // Index finger is considered bent if ADC value is less than this and the tone is turned off.
#define INDEX_STRAIGHT 2400 // 2555 // Index finger is considered straight if ADC value is more than this and the tone is turned back on.
#define MID_BENT 2170 // Middle finger considered bent if ADC value is less than this.
#define MID_STRAIGHT 2405 // Middle finger considered straight if ADC value is more than this.
#define RING_BENT 2330
#define RING_STRAIGHT 2550
#define RAMP_STEP (1.0f/256.0f) // Step multiplier for ramping tone off/on.

// SPI data 
uint16_t DAC_data ; // output value 

//DAC parameters 
// A-channel, 1x, active 
#define DAC_config_chan_A 0b0011000000000000 
// B-channel, 1x, active 
#define DAC_config_chan_B 0b1011000000000000 

//SPI configurations 
#define PIN_CS   5 
#define PIN_SCK  6 
#define PIN_MOSI 7 
#define SPI_PORT spi0 

//GPIO for timing the ISR 
#define ISR_GPIO 2 

// DDS sine table 
#define sine_table_size 256 
volatile int sin_table[sine_table_size] ; 

// Set limit of recording to 10 secs. At 100 Hz, this means the maximum number of samples per recording  
// (or in other words, the maximum length of the recording array) is 1000 samples. 
#define max_rec_samples 1000 // At 100 Hz this gives 10 seconds of recording time allowed. 
#define gesture_held_loops 15 // With 10 ms yield, this checks if the middle & ring finger bent gesture has been held for at least 150 ms to count it. 
#define idx_gesture_held_loops 5 // For the index finger bent gesture, check if it has been held for at least 50 ms to count it since it's just a toggle for tone. 

volatile bool tone_on = true; // Make the system boot with the tone generator on. 
volatile bool is_playing = false; // Flag to indicate if playback is in progress. 

// There are four modes of operation: 
enum Mode {idleMode, recordMode, record_availMode, playingMode};
volatile enum Mode currentMode = idleMode; // Variable to store the current mode, start in idleMode. 

unsigned int recorded_phase[max_rec_samples]; // Array to store the recorded phase increment (pitch) for each 10 ms loop.
volatile bool recorded_tone[max_rec_samples]; // Array to keep track of whether the tone was on (true) or muted (false) for each 10 ms loop. 
volatile int recording_length; // Number of samples in the recording. 
volatile int recording_array_index = 0; // Index to keep track of the number of samples recorded. 
volatile int playback_array_index = 0; // Index to keep track of the number of samples played back. 


// Alarm ISR 
static void alarm_irq(void) { 
    // Assert a GPIO when we enter the interrupt 
    gpio_put(ISR_GPIO, 1) ; 
    // Clear the alarm irq 
    hw_clear_bits(&timer_hw->intr, 1u << ALARM_NUM); 
    // Reset the alarm register 
    timer_hw->alarm[ALARM_NUM] = timer_hw->timerawl + DELAY ; 

    // Fractional multiplier for ramping tone down/up to prevent clicking when it's turned off/on. It ranges from [0.0, 1.0].
    static float ramp_amplitude = 1.0; 
    int sawtooth; // Variable to hold the sawtooth wave for the formant filter.
    static float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f; // Variables to hold the previous two input and output samples for the first formant filter.
    static float x1_2 = 0.0f, x2_2 = 0.0f, y1_2 = 0.0f, y2_2 = 0.0f; // For the second formant filter.

    if (tone_on){
        ramp_amplitude += (RAMP_STEP); // For fading tone in, step up 1/256 per sample so silence to full volume takes ~5 ms (256 samples at 50 kHz).
    }
    else{
        ramp_amplitude -= (RAMP_STEP); // For fading tone out so full volume to silence takes ~5 ms.
    }
    // Clamp when tone reaches max/min amplitude:
    if (ramp_amplitude > 1.0f){ 
        ramp_amplitude = 1.0f;
    }
    if (ramp_amplitude < 0.0f){
        ramp_amplitude = 0.0f;
    }

    phase_accum_main += phase_incr_main;
    // For formant filter:
    sawtooth = ((int)(phase_accum_main >> 20)) - 2048; // Gives a 12-bit sawtooth wave that ranges from 0 to 4095, then subtract 2048 to make it range from -2048 to 2047.
    
    if (formant){ // If the formant filter is on, use the sawtooth wave instead of the sine wave for the DAC output.
        // Both filters take the same sawtooth sample:
        float x0 = (float)sawtooth; // Current input sample for the first and second formant filter.
        float y0 = (f1_b0*x0) + (f1_b1*x1) + (f1_b2*x2) - (f1_a1*y1) - (f1_a2*y2); // Current output sample for the first formant filter.
        float y0_2 = (f2_b0*x0) + (f2_b1*x1_2) + (f2_b2*x2_2) - (f2_a1*y1_2) - (f2_a2*y2_2); // Current output sample for the second formant filter.
        // Shift the history of the input and output samples:
        x2 = x1; x1 = x0; y2 = y1; y1 = y0;
        x2_2 = x1_2; x1_2 = x0; y2_2 = y1_2; y1_2 = y0_2;

        float y0_sum = y0 + (y0_2*f2_level); // Sum the outputs of the two formant filters with F2's level depending on the F2_levels array.
        int y0_scaled = (int)((y0_sum*ramp_amplitude)*volume_scale); // Scale the output by the ramp amplitude and volume scale and clamp before adding 2048.
        if (y0_scaled > 2047){
            y0_scaled = 2047;
        }
        else if (y0_scaled < -2048){
            y0_scaled = -2048;
        }
        DAC_data = (DAC_config_chan_A | (y0_scaled + 2048) & 0xffff); // Add 2048 to make it range from 0 to 4095 for the DAC.
    }
    else{
        // DDS phase and sine table lookup:
        //Sine table ranges from -2047 to 2047, so we add 2048 to make it range from 0 to 4095 for the DAC. 
        DAC_data = (DAC_config_chan_A | ((int)((sin_table[phase_accum_main>>24]*ramp_amplitude)*volume_scale) + 2048) & 0xffff); // Volume scale included to use the same formula for volume mode. 
    }
    // Perform an SPI transaction
    spi_write16_blocking(SPI_PORT, &DAC_data, 1) ; // Sends the 16-bit command to the DAC over SPI.

    // De-assert the GPIO when we leave the interrupt 
    gpio_put(ISR_GPIO, 0) ; 
} 

static void set_formant_coeffs(float f1, float f2){
    // Calculate the formant filter coefficients:
    float f1_w0 = (2.0f*M_PI*f1)/Fs; // Normalized frequency of the first formant filter.
    float f1_alpha = sinf(f1_w0)/(2.0f*FORMANT_Q); // Bandwidth of the first formant filter.
    // Coefficients for the first formant filter (a0, a1, a2, b0, b1, b2) using the bilinear transform method.
    float a0 = 1.0f + f1_alpha;
    float a1 = -2.0f*cosf(f1_w0);
    float a2 = 1.0f - f1_alpha;
    float b0 = f1_alpha;
    float b1 = 0.0f;
    float b2 = -f1_alpha;
    // Divide by a0 to normalize the coefficients.
    f1_a1 = a1/a0; 
    f1_a2 = a2/a0;
    f1_b0 = b0/a0;
    f1_b1 = b1/a0;
    f1_b2 = b2/a0;

    float f2_w0 = (2.0f*M_PI*f2)/Fs; // Normalized frequency of the second formant filter.
    float f2_alpha = sinf(f2_w0)/(2.0f*FORMANT_Q); // Bandwidth of the second formant filter.
    // Coefficients for the second formant filter.
    float a0_2 = 1.0f + f2_alpha;
    float a1_2 = -2.0f*cosf(f2_w0);
    float a2_2 = 1.0f - f2_alpha;
    float b0_2 = f2_alpha;
    float b1_2 = 0.0f;
    float b2_2 = -f2_alpha;
    // Divide by a0 to normalize the coefficients.
    f2_a1 = a1_2/a0_2; 
    f2_a2 = a2_2/a0_2;
    f2_b0 = b0_2/a0_2;
    f2_b1 = b1_2/a0_2;
    f2_b2 = b2_2/a0_2;
}

// ================================================== 
// === protothread_ADC thread 
// ================================================== 
//
static PT_THREAD (protothread_ADC(struct pt *pt)) 
{ 
    PT_BEGIN(pt); 
    static unsigned int adc_index ; // ADC readings for the index, middle, and ring fingers. 
    static unsigned int adc_middle ; 
    static unsigned int adc_ring ; 
    static float theta_plus_60; // Variable to hold new 0 - 120 degree scale values for pitch. 
    
    static float fraction;
    static float volume_fraction;
    static float semitones; // Pitch as semitones above f_min: 0.0 to 36.0 (3 octaves x 12).
    static float pos_in_octave; //Position within the current octave in semitones (0.0 to 12.0)
    static int current_octave; // Which octave the pitch is in above f_min (0, 1, 2, (or 3 at the very top)).
    static int note; // The scale note (in semitones above A) that pos_in_octave gets snapped to.
    static float Fout; // Desired output frequency. 

    // For Sweep Mode in Formant Filter:
    static float sweep_position = 0.0f; // Used for vowel sweep ranging from 0.0 to 5.0.
    static int current_vowel; // Indexed 0 - 4
    static int next_vowel;
    static float frac_vowel_dist;

    static int index_bent_count = 0; // Count how many readings in a row have had the index finger bent to determine if the finger bent gesture is being made.
    static int bent_count = 0; // Count how many readings in a row have had the middle and ring fingers bent to determine if the record/playback gesture is being made.
    static bool gesture_held = false; // Variable to keep track of if the bent middle and ring finger gesture has been held for long enough to be acknowledged. 
    static bool index_gesture_held = false; // Variable to keep track of if the index finger bent gesture has been held for long enough to be acknowledged.
    static int last_vowel = -1; 
    static bool button_pressed; // Variable for acknowledging a button press.
    static int button_pressed_count = 0; // Count how many readings in a row have had the button pressed to determine if it's a valid press.
    static bool one_sec_press_done = false; // Flag to indicate if the button has been held for 1 second.

    static int counter = 0; // Counts 10 ms loops for heartbeat LED.

      while(1) { 
        // Read the voltages on the ADC pins (0V - 3.3V) and converts to 0 - 4095 counts.
        adc_select_input(ADC_INDEX_CHAN); // ADC_INDEX is connected to ADC channel 0.
        adc_index = adc_read() ;  
        adc_select_input(ADC_MIDDLE_CHAN); // ADC_MIDDLE is connected to ADC channel 1.
        adc_middle = adc_read() ;  
        adc_select_input(ADC_RING_CHAN); // ADC_RING is connected to ADC channel 2.
        adc_ring = adc_read() ; 

        button_pressed = !gpio_get(VOWEL_BUTTON); // Check if the button is pressed (active low).
        if (button_pressed){ // If the button is pressed:
            button_pressed_count += 1; // Increment the count of how many loops in a row the button has been pressed.
            if (button_pressed_count == 100){
                formant = !formant; // Toggle the formant filter on/off if the button is held for 1 second (100 loop).
                if (formant){
                    vowel = 0; // Always start at "ah" when the formant filter is turned on. 
                    f_min = 110; // Reset the minimum frequency to 110 Hz because the filter sounds better at lower frequencies.
                }
                else{
                    f_min = 220; // Reset the minimum frequency to 220 Hz when the formant filter is turned off.
                }
                one_sec_press_done = true; // Set the flag to indicate that the 1 second press has been done so that it 
                //doesn't keep toggling the formant filter on/off while the button is held.
            }
        }
        else{
            // If the button has been pressed for at least 30 ms (3 loops) and it hasn't been held for 1 second, acknowledge the button press and cycle through the vowels/pitch modes.
            if ((button_pressed_count >= 3) && (one_sec_press_done == false)){ 
                if (formant){ 
                    vowel = (vowel + 1) % 6; // Cycle through the 5 vowels + sweep mode with each press and wrap around to the first after sweep mode. 
                }
                else{
                    pitch_mode = (pitch_mode + 1) % 3; // Cycle through the 3 pitch modes with each press and wrap around to the first after the third. 
                    if (pitch_mode == 2){ // If the pitch mode is now the pentatonic scale, set the scale pointer to that scale and update the length
                        scale = pentatonic_scale;
                        scale_len = 6;
                    }  
                    else if (pitch_mode == 1){
                        scale = natural_minor_scale;
                        scale_len = 8;
                    }
                }
            }
            button_pressed_count = 0; // Reset the count if the button is not pressed.
            one_sec_press_done = false; // Reset the flag if the button is not pressed.
        }

        if (vowel == 5){// Sweep mode in formant filter mode:
            current_vowel = (int)sweep_position; // Vowel you are leaving in the sweep (0 - 4).
            next_vowel = (current_vowel + 1) % 5; // Vowel you are moving to in the sweep ("oo" wraps back to "ah").
            frac_vowel_dist = sweep_position - current_vowel; // How far the sweep is from current_vowel to next_vowel (0.0 = at current, 1.0 = at next).
            // Linear interpolation: Start at the current vowel's value and add the fraction of the gap to the next vowel's value to it. 
            // This allows the formants to slide smoothly between vowels instead of jumping.
            float f1 = F1_freqs[current_vowel] + (frac_vowel_dist*(F1_freqs[next_vowel] - F1_freqs[current_vowel]));
            float f2 = F2_freqs[current_vowel] + (frac_vowel_dist*(F2_freqs[next_vowel] - F2_freqs[current_vowel]));
            f2_level = F2_levels[current_vowel] + (frac_vowel_dist*(F2_levels[next_vowel] - F2_levels[current_vowel]));
            set_formant_coeffs(f1, f2); // Recompute the filter coefficients every loop for the in-between vowel.
            sweep_position += SWEEP_RATE; // Move a little further along the sweep each 10 ms loop.
            if (sweep_position >= 5.0f){
                sweep_position -= 5.0f; // Wrap back to the start (0.0 = "ah") after.
            }
            last_vowel = -1; // Forces a coefficient refresh when you tap out of sweep mode.
        }
        else if (vowel != last_vowel){ // If the vowel has changed, update the formant filter coefficients.
            set_formant_coeffs(F1_freqs[vowel], F2_freqs[vowel]);
            f2_level = F2_levels[vowel]; // Set the level of the second formant filter based on the vowel.
            last_vowel = vowel;
        }
        // These are true for only the one loop where the gesture is first acknowledged so that holding the gesture won't trigger the 
        // same action again and again.
        bool index_bent = false;
        bool bent = false;
        bool straightened = false;

        // Increment the count of how many loops in a row the fingers have been bent, and if they have been bent for at least 150 ms (15 loops) then acknowledge the gesture.
        if (adc_index < INDEX_BENT){ // Checking if index finger is bent. 
            index_bent_count += 1; 
        }
        else{
            index_bent_count = 0;
        }
        if ((adc_middle < MID_BENT) && (adc_ring < RING_BENT)){ // Checking if middle and ring finger are bent. 
            bent_count += 1;
        }
        else{
            bent_count = 0;
        }
        // If the bent index gesture hasn't been acknowledged yet and it has now been held for at least 150 ms:
        if ((index_gesture_held == false) && (index_bent_count >= idx_gesture_held_loops)){ 
            index_gesture_held = true;
            index_bent = true;
        }
        // If the gesture has been acknowledged and the index finger gets straightened:
        else if ((index_gesture_held == true) && (adc_index > INDEX_STRAIGHT)){ 
            index_gesture_held = false;
        }
        // If the bent middle and ring fingers gesture hasn't been acknowledged yet and it has now been held for at least 150 ms:
        if ((gesture_held == false) && (bent_count >= gesture_held_loops)){ 
            gesture_held = true;
            bent = true;
        }
        // If the gesture has been acknowledgedd and either the middle or ring finger gets straightened:
        else if ((gesture_held == true) && (adc_middle > MID_STRAIGHT || adc_ring > RING_STRAIGHT)){ 
            gesture_held = false;
            straightened = true;
        }
        // If middle and ring fingers are bent when in idle mode, enter recording mode.
        if ((currentMode == idleMode) && (bent)){ 
            recording_array_index = 0;
            currentMode = recordMode;
        }
        // While recording, if the fingers are straightened or you reach max recording length, stop recording, note the length of the recording, and enter
        // recording available mode.
        else if ((currentMode == recordMode) && (straightened || recording_array_index == max_rec_samples)){ 
            recording_length = recording_array_index;
            currentMode = record_availMode;
        }
        // If the fingers are bent when a recording is available, enter playback mode.
        else if ((currentMode == record_availMode) && bent){
            playback_array_index = 0;
            is_playing = true;
            currentMode = playingMode;
        }
        // While in playback mode, if the fingers are bent or the full recording is done being played, go back to idle mode. 
        else if ((currentMode == playingMode) && (bent || (playback_array_index == recording_length))){
            is_playing = false;
            tone_on = false; // Turn the tone off after playback so it is clear the playback is done. 
            currentMode = idleMode;
        }

       if ((currentMode == idleMode) || (currentMode == recordMode)){ // Only allow tone to be turned off/on when not in playback/recording available mode.
            if (index_bent){ // Toggle the tone on/off when the index finger is bent.
                tone_on = !tone_on;
            }
        }
        else if (currentMode == record_availMode){ //  If in record available mode, turn off the tone so you can hear the recording when you play it back.
            tone_on = false;
        }
        
        theta_plus_60 = theta + 60.0f; // Change theta from -60 to 60 degrees to a 0 - 120 scale.
        volume_fraction = (30.0f - volume)/60.0f; // Change volume from -30 to 30 degrees to a 0-1 scale, and also invert it so that tilting the glove up increases volume rather than decreases.
        // Ears hear loudness logarithmically, so linear volume mapping would leave most of the tilt sounding nearly full and just squeeze the 
        // most of the change into the bottom few degrees. To spread the change more evenly across the tilt, square the fraction: 
        volume_scale = volume_fraction*volume_fraction;
       
        if (!is_playing){ // Don't modify the live pitch during playback so it doesn't overwrite the recorded phase increments. 
            fraction = theta_plus_60/120.0f; // Change theta from 0 - 120 degrees to a 0-1. 
            semitones = octaves * fraction * 12.0f; // Convert the 0 - 1 wrist fraction to semitones above f_min.
            if (pitch_mode != 0){
                current_octave = (int)(semitones/12.0f); // Get the current octave, either 0, 1, 2, or 3.
                pos_in_octave = semitones - (current_octave * 12.0f); // Get the position in the current octave the note (can be 0.0 to 12.0).
                // Find which two neighbouring scale notes pos_in_octave lies between, then snap to whichever is closer:
                for (int i = 0; i < scale_len - 1; i++){
                    if ((pos_in_octave >= scale[i]) && (pos_in_octave <= scale[i + 1])){ // If the position in the octave is between two scale notes:
                        // Snap to the closest one.
                        if ((pos_in_octave - scale[i]) < (scale[i + 1] - pos_in_octave)){
                            note = scale[i]; // Snap to the lower scale note if it's closer.
                        }
                        else{
                            note = scale[i + 1]; // Snap to the higher scale note if it's closer.
                        }
                    }
                }
                semitones = (current_octave * 12.0f) + note; // Get the total number of semitones from the base frequency (f_min);
            }
            // Exponential pitch mapping: Each degree of rotation multiplies frequency by the same ratio, so that pitch steps sound even.
            // 0 - 120 degrees spans octaves (3 in our case) doublings above f_min (220 - 440 Hz = 1st octave, 440 - 880 Hz = 2nd octave, 880 - 1760 Hz = 3rd octave).
            // This gives the equation Fout = f_min * 2^(octaves * fraction). Each semitone multiplies the frequency by 2^(1/12), so 12 semitones = one octave.
            //Fout = f_min * (powf(2.0f,(octaves*fraction))); 
            Fout = f_min * (powf(2.0f,(semitones/12.0f))); // Fout = f_min * 2^(semitones/12)
            phase_incr_main = (Fout * two32)/Fs; // Phase step added to the accumulator each DDS sample (every 20 us): N = (Fout/Fs)* 2^32.
        }

        if (currentMode == recordMode){
            recorded_phase[recording_array_index] = phase_incr_main; // Store the phase increment values in the array.
            recorded_tone[recording_array_index] = tone_on; // Mark whether or not the tone was muted on this loop and store the answer in the recorded_tone array. 
            recording_array_index++; // Increment the recording array index. 
        }

        if (currentMode == playingMode){
            phase_incr_main = recorded_phase[playback_array_index]; // Set the phase increment to the recorded value at the index of the recordings array. 
            tone_on = recorded_tone[playback_array_index]; // Set whether the tone should be muted or not for this loop of the recording by reading the current index of the recorded_tone array. 
            playback_array_index++; // Move to the next recorded sample. 
        }

        counter += 1;
        if (counter >= 20){ // Every 20 loops (200 ms):
            gpio_put(LED_PIN, !gpio_get(LED_PIN)); // Toggle the LED so a steady blink means this ADC thread is running and not frozen.
            counter = 0;
        }

        PT_YIELD_usec(10000) // Yield for 10 ms (100 Hz rate).
      } // END WHILE(1) 
      // every thread ends with PT_END(pt); 
      PT_END(pt); 
}


int main() {
    set_sys_clock_khz(150000, true) ;

    // Initialize stdio
    stdio_init_all();

    // Power cycle IMU using GPIO 13 so that it doesn't get stuck mid-transaction when you start the program.
    gpio_init(power_IMU);
    gpio_set_dir(power_IMU, GPIO_OUT);
    // Change GPIO pin's drive strength from default 4mA to 12mA to ensure enough voltage to power the IMU.
    gpio_set_drive_strength(power_IMU, GPIO_DRIVE_STRENGTH_12MA);  
    // Set low, wait 10ms, set high, wait 100ms.
    gpio_put(power_IMU, 0);
    sleep_ms(10);
    gpio_put(power_IMU, 1);
    sleep_ms(100); // Give enough time for register access.

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// I2C CONFIGURATION ////////////////////////////
    i2c_init(I2C_CHAN, I2C_BAUD_RATE) ;
    gpio_set_function(SDA_PIN, GPIO_FUNC_I2C) ;
    gpio_set_function(SCL_PIN, GPIO_FUNC_I2C) ;

    // MPU6050 initialization
    mpu6050_reset();
    sleep_ms(100); // Give some time for MPU6050 readings to stabilise before reading and using them.
    mpu6050_read_raw(acceleration, gyro);

    // Need the complementary filter to start with the current angle of the glove rather than 0, in case it's powered on when the glove is at a different angle.
    // So need to read the accelerometer and use its reading.
    float ax_float = fix2float15(acceleration[0]);
    float ay_float = fix2float15(acceleration[1]); 
    float az_float = fix2float15(acceleration[2]); 
    ax_filtered = ax_float; // Start the global low pass filter values at the current accelerometer readings.
    ay_filtered = ay_float;
    az_filtered = az_float;
    float accel_angle = atan2f(ax_filtered, az_filtered)*(180.0f/M_PI);
    comp_angle = accel_angle;
    float volume_accel_angle = atan2f(ay_filtered, az_filtered)*(180.0f/M_PI);
    volume_comp_angle = volume_accel_angle;

     //////////////////////////////////////////////////////////////////////// 
    ///////////////////////// PWM CONFIGURATION //////////////////////////// 
    //////////////////////////////////////////////////////////////////////// 

    // Find out which PWM slice is connected to GPIO 5 (it's slice 2).
    // Only its counter is used as a timer, GPIO 5's pin itself is used as the SPI chip select. 
    slice_num = pwm_gpio_to_slice_num(5); 

    // Mask our slice's IRQ output into the PWM block's single interrupt line, 
    // and register our interrupt handler 
    pwm_clear_irq(slice_num); 
    pwm_set_irq_enabled(slice_num, true); 
    irq_set_exclusive_handler(PWM_IRQ_WRAP, on_pwm_wrap); 
    irq_set_enabled(PWM_IRQ_WRAP, true); 

    // This section configures the period of the PWM signals 
    pwm_set_wrap(slice_num, WRAPVAL) ; 
    pwm_set_clkdiv(slice_num, CLKDIV) ; 

    // Start the channel 
    pwm_set_mask_enabled((1u << slice_num)); 

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////////// ROCK AND ROLL ////////////////////////////
    ////////////////////////////////////////////////////////////////////////

    // Initialize SPI channel (channel, baud rate set to 20MHz) 
    spi_init(SPI_PORT, 20000000) ; 
    // Format (channel, data bits per transfer, polarity, phase, order) 
    spi_set_format(SPI_PORT, 16, 0, 0, 0); 

    // Setup the ADC
    adc_init() ; 
    adc_gpio_init(ADC_INDEX) ; 
    adc_gpio_init(ADC_MIDDLE) ;
    adc_gpio_init(ADC_RING) ; 
 
    // set up LED gpio 25 
    gpio_init(LED_PIN) ;   
    gpio_set_dir(LED_PIN, GPIO_OUT) ; 
    gpio_put(LED_PIN, true); 

    // Setup the ISR-timing GPIO 
    gpio_init(ISR_GPIO) ; 
    gpio_set_dir(ISR_GPIO, GPIO_OUT); 
    gpio_put(ISR_GPIO, 0) ; 

    // Force the Pico's on-board switching regulator into PWM mode (GPIO23 high) rather than switching in power-saving bursts 
    // to reduce audibleripple/noise on the 3.3 V rail.
    gpio_init(23);
    gpio_set_dir(23, GPIO_OUT);
    gpio_put(23, 1);

    // Formant Filter Button:
    gpio_init(VOWEL_BUTTON);
    gpio_set_dir(VOWEL_BUTTON, GPIO_IN);
    gpio_pull_up(VOWEL_BUTTON);

    //GPIO 2 is being used to measure how long the interrupt 
    //service routine (ISR) takes. It's not connected to the DAC. 
    // Map SPI signals to GPIO ports 
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI); 
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI); 
    gpio_set_function(PIN_CS, GPIO_FUNC_SPI) ;  

    // === Build the sine lookup table ======= 
    // scaled to produce values between 0 and 4096 
    int ii; 
    for (ii = 0; ii < sine_table_size; ii++){ 
         sin_table[ii] = (int)(2047*sin((float)ii*6.283/(float)sine_table_size)); 
    } 

    // Enable the interrupt for the alarm (we're using Alarm 0) 
    hw_set_bits(&timer_hw->inte, 1u << ALARM_NUM) ; 
    // Associate an interrupt handler with the ALARM_IRQ 
    irq_set_exclusive_handler(ALARM_IRQ, alarm_irq) ; 
    // Enable the alarm interrupt 
    irq_set_enabled(ALARM_IRQ, true) ; 
    // Write the lower 32 bits of the target time to the alarm register, arming it. 
    timer_hw->alarm[ALARM_NUM] = timer_hw->timerawl + DELAY ; 

    // on_pwm_wrap()'s ISR does an I2C read of the IMU 1000 times a second, which blocks the 
    // DDS ISR every 1 ms and causes the tone to sound very warped. To fix it, we are setting the DDS ISR's priority
    // higher than PWM_IRQ_WRAP's, so that it can preempt the PWM ISR for just ~2us to send the sample to the DAC.
    irq_set_priority(ALARM_IRQ, 0x10); // This is a lower number than the default of 0x80 and the lower the number, the higher the priority.

    // === config threads ======================== 
    pt_add_thread(protothread_ADC) ; 
    pt_schedule_start ;
}

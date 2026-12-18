/*

-- BREADBOARD CONNECTIONS --

-- Rotary Encoders from L -> R --
-- RE1: trigger mode/level -- 
-- RE2: div mode/scale -- 
-- RE3 (button): desired measurement -- 
-- RE4: cursor position --
-- RE5: trace position --

-- black wires: GND -- 
-- red wires: 3.3V pico power --
-- green wires: GPIO connections --
-- orange wires: inter-circuit connectons --

-- jumper wire: ADC read -> U1A pin 1 (output)

-- GPIOs used: every single one except 11 (might be fried) -- 
-- GND signal/probe: row 7 -- 
-- INPUT signal/probe: row 24 -- 

*** per Hunter Adam's description in VGA_Graphics/Animation_Demo/animation.c
*** https://github.com/vha3/Hunter-Adams-RP2040-Demos/blob/master/VGA_Graphics/Animation_Demo/animation.c
-- GPIO 16 -> VGA Hsync --
-- GPIO 17 -> VGA Vsync --
-- GPIO 18 -> VGA Green lo-bit -> 470 ohm resistor -> VGA_Green --
-- GPIO 19 -> VGA Green hi_bit -> 330 ohm resistor -> VGA_Green --
-- GPIO 20 -> 330 ohm resistor -> VGA-Blue --
-- GPIO 21 -> 330 ohm resistor -> VGA-Red --

*/

#include "hardware/gpio.h"
#include "hardware/timer.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/pwm.h"

#include "pico/stdlib.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "stdlib.h"

#include "VGA/vga16_graphics_v3.h"
#include "pt_cornell_rp2040_v1_4.h"

// PWM wrap value and clock divide value
// For a CPU rate of 150 MHz, this gives
// a PWM frequency of 1 kHz
#define WRAPVAL 6000
#define CLKDIV 25.0f

// PWM GPIO
#define PWM_OUT 4

// draw params
#define TEXT_COLOR YELLOW
#define GRID_COLOR WHITE
#define AXES_COLOR YELLOW 
#define WAVEFORM_COLOR GREEN
#define CURSOR1_COLOR YELLOW
#define CURSOR2_COLOR CYAN

#define VGA_WIDTH 640
#define VGA_HEIGHT 480
#define PLOT_WIDTH 530
#define PLOT_HEIGHT 360
#define LEFT_EDGE ((VGA_WIDTH - PLOT_WIDTH) / 2)
#define RIGHT_EDGE (LEFT_EDGE + PLOT_WIDTH)
#define PLOT_TOP ((VGA_HEIGHT - PLOT_HEIGHT) / 2)
#define PLOT_BOTTOM (PLOT_TOP + PLOT_HEIGHT)
#define CENTER_X (LEFT_EDGE + PLOT_WIDTH / 2)
#define CENTER_Y (PLOT_TOP + PLOT_HEIGHT / 2)

// params for drawing grid & plot 
#define X_DIVS 10
#define Y_DIVS 8 
// separation for each Y_DIV
#define GRIDY_SPACE (PLOT_HEIGHT / 8)
#define TICKS_PER_DIV 5
#define TICK_LENGTH 7

// GPIOs for rotary encoder to adjust trigger 
#define TA_PIN 2
#define TB_PIN 3
#define TSW_PIN 5 // low when button pressed 

// GPIOs for V/div and t/div rotary encoder
#define DIV_A_PIN 6
#define DIV_SW_PIN 7
#define DIV_B_PIN 8

// GPIOs for rotary encoder to adjust measurement cursors
#define CUR_A_PIN 12
#define CUR_SW_PIN 13
#define CUR_B_PIN 14

#define MEAS_SW_PIN 10 // button for selecting Vpp, mean, or frequency

// GPIOs for rotary encoder to adjust horizontal/vertical position 
#define POS_A_PIN 9
#define POS_SW_PIN 27
#define POS_B_PIN 28

// GPIO to switch btwn divider
#define RANGE_PIN 15

#define LED_PIN 25 // GPIO for blinky heartbeat 
#define ADC_PIN 26 // GPIO to read ADC
#define ADC_MUX 0

// sample params
#define DISPLAY_SAMPLES 256
#define RING_SAMPLES 512
#define RING_SIZE_BITS 10 // 2^10 bytes (512 samples, 2 bytes each)
#define RING_SIZE_BYTES (1u << RING_SIZE_BITS)
#define ADC_BUFFER_MASK (RING_SAMPLES - 1) // Wrap indexes at 512
#define HORIZONTAL_OFFSET_LIMIT ((RING_SAMPLES - DISPLAY_SAMPLES) / 2)

// sample numbers 
#define PRE_TRIGGER 128
#define POST_TRIGGER 127

// for trigger y-level
#define TRIGGER_MIN 0
#define TRIGGER_MAX 4095
#define TRIGGER_STEP 16

// trigger modes
#define AUTO_MODE 0
#define NORMAL_MODE 1
#define SINGLE_MODE 2

// div modes and params
#define VOLTAGE_DIV_MODE 0
#define TIME_DIV_MODE 1
#define VOLTAGE_DIV_CHOICES 7
#define TIME_DIV_CHOICES 5
#define VOLTAGE_DIV_MIN 0
#define TIME_DIV_MIN 0

// position modes & params
#define HORIZONTAL_POSITION_MODE 0
#define VERTICAL_POSITION_MODE 1
#define POSITION_STEP_SAMPLES 2
#define POSITION_STEP_PIXELS 20

// measurement modes
#define CURSOR_OFF 0
#define FIRST_CURSOR 1
#define SECOND_CURSOR 2
#define CURSORS_LOCKED 3

#define MEASURE_VPP 0
#define MEASURE_MEAN 1
#define MEASURE_FREQUENCY 2
#define CURSOR_STEP_SAMPLES 1

// ADC params
#define ADC_CLOCK_FREQ 48000000.0f

// measured using multimeter
#define FRONTEND_VRAIL 3.21f 
#define FRONTEND_VB_LO 1.77f

// Auto-range detects samples close to either ADC limits (+/-)
// Require multiple clipped samples in each ring window and consecutive windows before switch
#define CLIP_HIGH_RAW 4050u
#define CLIP_LOW_RAW 45u
#define CLIP_SAMPLES_REQUIRED 8u
#define CLIP_WINDOWS_REQUIRED 3
// Choose wait much higher  RC  (910K * ~30pF ~= 100k * ~270pf ~= 27 us )
// C based on trimmer
#define FRONTEND_SETTLE_US 100000u 

// trigger vars
volatile int trigger_mode = AUTO_MODE;
static volatile int single_armed = 0;

// Variable to hold PWM slice number
uint slice_num ;

// default trigger level = midplot 
static volatile int trigger_level = 2048;

// time/div vars
static volatile int div_mode = TIME_DIV_MODE;

// possible settings 
static int time_div_us[] = {60, 100, 250, 500, 1000, 2500};
static float v_div[] = {0.1f, 0.2f, 0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f}; 

// default settings: 500us/div & 2.0V/div
static volatile int time_div_index = 3;
static volatile int voltage_div_index = 4;
static volatile int prev_time_div_index;

// has timebase changed?
static volatile int timebase_dirty = 0;

// initial position of 0V 
static volatile int zero_y = CENTER_Y; 
static volatile int position_mode = HORIZONTAL_POSITION_MODE;

// changes where 256 sample display window starts in 512 sample capture buffer
// (can show before/after)
static volatile int horizontal_offset_samples = 0;

static volatile int cursor_mode = CURSOR_OFF;
static volatile int cursor1_index = DISPLAY_SAMPLES / 4;
static volatile int cursor2_index = (3 * DISPLAY_SAMPLES) / 4;
static volatile int measurement_type = MEASURE_VPP;
static volatile int measurement_capture_valid = 0;

// ranges: low select 2:1, high select 10:1
static int range_10to1 = 0;
static int clip_windows = 0;
static uint32_t range_settle_until_us = 0;
static int adc_snapshot_valid = 0;
static uint16_t frontend_adc_val = 0;
static float frontend_v_adc = 0.0f;
static float frontend_v_in = 0.0f;


// ISR to handle button presses and rotary encoder turns
void controls_isr(uint gpio, uint32_t events) {
    ////////////////////////////
    // HANDLE BUTTON PRESSESS //
    ////////////////////////////

    // handle trigger encoder press
    if (gpio == TSW_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        if (trigger_mode == SINGLE_MODE) {
            if (single_armed) {
                // A press while armed exits Single and returns to Auto.
                single_armed = 0;
                trigger_mode = AUTO_MODE;
            } else {
                // A press while holding rearms the next Single capture.
                single_armed = 1;
            }
        }
        else if (trigger_mode == AUTO_MODE) {
            trigger_mode = NORMAL_MODE;
        }
        else {
            // Entering Single arms it for one capture.
            trigger_mode = SINGLE_MODE;
            single_armed = 1;
        }
        return;
    }

    // handle DIV encoder press
    if (gpio == DIV_SW_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        div_mode = !div_mode;
        return;
    }

    // handle POS encoder press
    if (gpio == POS_SW_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        position_mode = !position_mode;
        return;
    }

    // handle CUR encoder press
    if (gpio == CUR_SW_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        // change mode and wrap around
        cursor_mode++;
        if (cursor_mode > CURSORS_LOCKED) cursor_mode = CURSOR_OFF;

        // when entering FIRST_CURSOR state, reset cursor1 and cursor2 index to 1/4 and 3/4 sample window 
        if (cursor_mode == FIRST_CURSOR) {
            cursor1_index = DISPLAY_SAMPLES / 4;
            cursor2_index = (3 * DISPLAY_SAMPLES) / 4;
            measurement_capture_valid = 0; // -> capture new trace
        }
        else if (cursor_mode == CURSOR_OFF) {
            // frozen capture is now unneeded 
            measurement_capture_valid = 0;
        }
        return;
    }

    // handle MEAS button press
    if (gpio == MEAS_SW_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        measurement_type++;
        if (measurement_type > MEASURE_FREQUENCY) measurement_type = MEASURE_VPP;
        return;
    }

    //////////////////////
    // HANDLE ROTATIONS //
    //////////////////////

    // adjusting trigger
    if (gpio == TA_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        // if B is high -> CW rotation -> increment trigger lvl
        if (gpio_get(TB_PIN)){
            trigger_level += TRIGGER_STEP;
            if (trigger_level > TRIGGER_MAX) trigger_level = TRIGGER_MAX;
        }

        // if B is low -> CCW rotation -> decrement trigger lvl   
        else {
            trigger_level -= TRIGGER_STEP; 
            if (trigger_level < TRIGGER_MIN) trigger_level = TRIGGER_MIN; 
        }
    }

    // adjusting time/div or voltage/div
    else if (gpio == DIV_A_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        // if B is high -> CW rotation -> increment index
        if (gpio_get(DIV_B_PIN)) {
            if (div_mode == TIME_DIV_MODE) {
                prev_time_div_index = time_div_index;
                time_div_index ++;
                if (time_div_index > TIME_DIV_CHOICES) time_div_index = TIME_DIV_CHOICES; 
                if (time_div_index != prev_time_div_index) timebase_dirty = 1;
            }
            else {
                voltage_div_index ++;
                if (voltage_div_index > VOLTAGE_DIV_CHOICES) voltage_div_index = VOLTAGE_DIV_CHOICES;
            }
        }

        // if B is high -> CW rotation -> decrement index
        else {
            if (div_mode == TIME_DIV_MODE) {
                prev_time_div_index = time_div_index;
                time_div_index --;
                if (time_div_index < TIME_DIV_MIN) time_div_index = TIME_DIV_MIN; 
                if (time_div_index != prev_time_div_index) timebase_dirty = 1;
            }
            else {
                voltage_div_index --;
                if (voltage_div_index < VOLTAGE_DIV_MIN) voltage_div_index = VOLTAGE_DIV_MIN; 
            }
        }
    }
    // adjusting horizontal/vertical position
    if (gpio == POS_A_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        // if B is high -> CW rotation -> increment position
        if (gpio_get(POS_B_PIN)) {
            if (position_mode == HORIZONTAL_POSITION_MODE) {
                horizontal_offset_samples += POSITION_STEP_SAMPLES;
                if (horizontal_offset_samples > HORIZONTAL_OFFSET_LIMIT) {
                    horizontal_offset_samples = HORIZONTAL_OFFSET_LIMIT;
                }
            }
            else {
                zero_y -= POSITION_STEP_PIXELS;
                if (zero_y < PLOT_TOP) zero_y = PLOT_TOP;
            }
        }
        // if B is low -> CCW rotation -> decrement position
        else {
            if (position_mode == HORIZONTAL_POSITION_MODE) {
                horizontal_offset_samples -= POSITION_STEP_SAMPLES;
                if (horizontal_offset_samples < -HORIZONTAL_OFFSET_LIMIT) {
                    horizontal_offset_samples = -HORIZONTAL_OFFSET_LIMIT;
                }
            }
            else {
                zero_y += POSITION_STEP_PIXELS;
                if (zero_y > PLOT_BOTTOM) zero_y = PLOT_BOTTOM; 
            }
        }
    }

    // adjusting cursors
    if (gpio == CUR_A_PIN && (events & GPIO_IRQ_EDGE_FALL)) {
        if (gpio_get(CUR_B_PIN)) {
            // move cursor right
            if (cursor_mode == FIRST_CURSOR) {
                cursor1_index += CURSOR_STEP_SAMPLES;
                if (cursor1_index >= DISPLAY_SAMPLES) cursor1_index = DISPLAY_SAMPLES - 1;
            }
            else if (cursor_mode == SECOND_CURSOR) {
                cursor2_index += CURSOR_STEP_SAMPLES;
                if (cursor2_index >= DISPLAY_SAMPLES) cursor2_index = DISPLAY_SAMPLES - 1;
            }
        }
        else {
            // move cursor left 
            if (cursor_mode == FIRST_CURSOR) {
                cursor1_index -= CURSOR_STEP_SAMPLES;
                if (cursor1_index < 0) cursor1_index = 0;
            }
            else if (cursor_mode == SECOND_CURSOR) {
                cursor2_index -= CURSOR_STEP_SAMPLES;
                if (cursor2_index < 0) cursor2_index = 0;
            }
        }
    }
        
    else {
        return; 
    }
}

volatile float sample_rate; 
static uint32_t ring_settle_us = 0;     

void set_sample_rate (int index) {
    // total time shown across plot currently 
    float timespan_s = (float)X_DIVS * time_div_us[index] / 1000000.0f;
    // samples/s needed to span plot 
    float target_rate = (DISPLAY_SAMPLES - 1) / timespan_s;
    float divider = ADC_CLOCK_FREQ / target_rate - 1.0f;

    adc_set_clkdiv(divider);
    sample_rate = ADC_CLOCK_FREQ/ (divider + 1.0f);
}

// DMA continuously writes samples to ring
// adc_buffer start address must be 1024-byte algined to match DMA ring wrapping 
// (else may write partway/outside array)
static volatile uint16_t adc_buffer[RING_SAMPLES]__attribute__((aligned(RING_SIZE_BYTES)));

// snapshot to be read while DMA continues sampling
static uint16_t adc_snapshot[RING_SAMPLES];

// Holds the full ring snapshot so the display window can move left or right
static uint16_t display_capture[RING_SAMPLES];
static int display_capture_valid = 0;
static int captured_trigger_index = -1;

// copies only displayed window for cursor measurements
static uint16_t measurement_samples[DISPLAY_SAMPLES];

// to be measured
static float measurement_sample_rate = 0.0f;
static int measurement_time_div_index = 0;
static int measurement_trigger_index = -1;
static float measurement_result = 0.0f;
static int measurement_result_valid = 0;

// DMA channe;
static int data_chan;

// trigger search result 
static int best_crossing = -1; 

// copy ring from its oldest to newest
static void copy_adc_ring_snapshot(void)
{
    // read DMA waddr
    uintptr_t write_address = (uintptr_t)dma_hw->ch[data_chan].write_addr;
    uintptr_t buffer_address = (uintptr_t)adc_buffer;

    // convert addr to sample index
    uint32_t oldest_index = (uint32_t)(write_address - buffer_address) / sizeof(adc_buffer[0]);
    oldest_index &= ADC_BUFFER_MASK; // mask to stay within 512

    // loop to copy 
    for (uint32_t i = 0; i < RING_SAMPLES; ++i) {
        uint32_t sample_index = (oldest_index + i) & ADC_BUFFER_MASK;
        adc_snapshot[i] = adc_buffer[sample_index];
    }
    adc_snapshot_valid = 1; 
}

// Switch from 2:1 to 10:1 after clipping  across multiple windows
// The range stays at 10:1 until the next reset 
static int auto_range_check(void)
{   
    // stay in 10:1 if already there
    if (range_10to1) {
        clip_windows = 0;
        return 0;
    }

    // count samples near ADC limits (0 or 4096)
    unsigned clipped_samples = 0;
    for (uint32_t i = 0; i < RING_SAMPLES; ++i) {
        if (adc_snapshot[i] >= CLIP_HIGH_RAW || adc_snapshot[i] <= CLIP_LOW_RAW) {
            ++clipped_samples;
        }
    }

    // cmp against minimum samples required to consider window as clipped
    if (clipped_samples < CLIP_SAMPLES_REQUIRED) {
        clip_windows = 0;
        return 0;
    }

    ++clip_windows;
    if (clip_windows < CLIP_WINDOWS_REQUIRED) return 0;

    // Preserve the trigger level when changing range
    // convert adc reading to V
    float trigger_adc_v = (float)trigger_level * FRONTEND_VRAIL / 4096.0f;
    // recall that V = 0.5Vin + 0.5Vrail
    float trigger_input_v = (trigger_adc_v - 0.5f * FRONTEND_VRAIL) / 0.5f;
    // new trigger values 
    float new_trigger_adc_v = 0.1f * trigger_input_v + 0.9f * FRONTEND_VB_LO;
    int new_trigger_level = (int)(new_trigger_adc_v * 4096.0f / FRONTEND_VRAIL);

    if (new_trigger_level < TRIGGER_MIN) new_trigger_level = TRIGGER_MIN;
    if (new_trigger_level > TRIGGER_MAX) new_trigger_level = TRIGGER_MAX;

    range_10to1 = 1;
    trigger_level = new_trigger_level;
    // toggle GPIO to switch divider using digital switch
    gpio_put(RANGE_PIN, 1);

    //reset
    clip_windows = 0;

    uint32_t now_us = time_us_32();
    range_settle_until_us = now_us + FRONTEND_SETTLE_US;

    // DMA will keep sampling during range switch -> mix of old and new range samples
    // RING_SAMPLES/sample_rate = refill time (s)
    uint32_t refill_us = (uint32_t)(1000000.0f * (float)RING_SAMPLES / sample_rate) + 1000u;
    if (refill_us < FRONTEND_SETTLE_US) refill_us = FRONTEND_SETTLE_US;
    ring_settle_us = now_us + refill_us;

    // fix: discard old-range samples until the analog settled and the DMA ring refilled with new range
    // mark old invalid 
    display_capture_valid = 0;
    captured_trigger_index = -1;
    measurement_capture_valid = 0;
    measurement_trigger_index = -1;
    measurement_result_valid = 0;

    return 1; // range has been switched
}

static float adc_to_v(uint16_t raw)
{
    // uses the measured 3V3 rail as ADC max
    return (float)raw * FRONTEND_VRAIL / 4096.0f;
}

// estimate input voltage from ADC sample given current range
static float adc_to_input_v(uint16_t raw)
{
    float adc_v = adc_to_v(raw);

    // recall  V = 0.1Vin + 0.9Vrail for 10:1
    if (range_10to1) {
        return (adc_v - 0.9f * FRONTEND_VB_LO) / 0.1f;
    }
    // recall  V = 0.5Vin + 0.5Vrail for 2:1
    return (adc_v - 0.5f * FRONTEND_VRAIL) / 0.5f;
}

// convert ADC val to y pixel coordinate
static int adc_to_y(uint16_t raw, int vdiv_index)
{
    float input_v = adc_to_input_v(raw);
    // based on V/div
    float pixels_per_volt = (float)GRIDY_SPACE / v_div[vdiv_index];

    return zero_y - (int)(input_v * pixels_per_volt);
}

// calculate vpp, mean, freq based on selected window (samples btwn cursors)
static void calculate_cursor_measurement(void)
{
    int first = cursor1_index;
    int last = cursor2_index;
    int selected_measurement = measurement_type;

    // swap if cursor position reversed
    if (first > last) {
        int temp = first;
        first = last;
        last = temp;
    }

    uint16_t minimum = measurement_samples[first];
    uint16_t maximum = measurement_samples[first];
    float sum_volts = 0.0f;

    // loop over samples btwn cursors -> find min/max
    for (int i = first; i <= last; ++i) {
        uint16_t sample = measurement_samples[i];
        if (sample < minimum) minimum = sample;
        if (sample > maximum) maximum = sample;
        sum_volts += adc_to_input_v(sample);    // accumulate V 
    }

    // calc vpp as just max - min
    if (selected_measurement == MEASURE_VPP) {
        measurement_result = adc_to_input_v(maximum) - adc_to_input_v(minimum);
        measurement_result_valid = 1;
    }
    // calc mean as just summation / sample num (since samples are evenly spaced)
    else if (selected_measurement == MEASURE_MEAN) {
        measurement_result = sum_volts / (float)(last - first + 1);
        measurement_result_valid = 1;
    }

    // calc frequency
    else {
        float threshold = ((float)minimum + (float)maximum) * 0.5f;
        int crossing_count = 0; // count rising edges
        int first_crossing = -1;
        int last_crossing = -1;

        // scan for edges -> find first, last, and count
        for (int i = first + 1; i <= last; ++i) {
            if ((float)measurement_samples[i - 1] < threshold &&
                (float)measurement_samples[i] >= threshold) {
                if (crossing_count == 0) first_crossing = i;
                last_crossing = i;
                crossing_count++;
            }
        }


        // ≥ 2 rising edges to calculate frequency
        // crossing_count - 1: num complete periods btwn first and last crossing
        // last_crossing - first_crossing: num sample intervals (time btwn samples -> 20 us @ 50,000 samples/s)
        // measurement_sample_rate: samples/s
        if (crossing_count >= 2 && last_crossing > first_crossing && measurement_sample_rate > 0.0f) {
            int complete_periods = crossing_count - 1;
            // frequency = complete periods * sample_rate / sample intervals 
            measurement_result = (float)complete_periods * measurement_sample_rate / (float)(last_crossing - first_crossing);
            measurement_result_valid = 1;
        }
        else {
            measurement_result_valid = 0;
        }
    }
}

// edge trigger
int trigger_search(int level)
{
    best_crossing = -1;
    int distance; 
    int best_distance = 10000;
    // display needs 128 pre-trigger samples & 127 post-trigger samples
    for (int i = PRE_TRIGGER; i < RING_SAMPLES - POST_TRIGGER - 1; i ++ ) {
        // detect rising edge (cross from below -> above trigger level)
        if((adc_snapshot[i-1] < level) && (adc_snapshot[i] >= level)){
            distance = i - 256; 
            // choose edge closest to index 256 -
            if (distance < 0) distance *= -1; 
            if (distance < best_distance) {
                best_crossing = i;
                best_distance = distance; 
            }
        }
    }
    return best_crossing;
}

// helper to jkeep start index for current dispalyed window contained in ring buffer
static int limit_display_start(int start)
{
    int max_start = RING_SAMPLES - DISPLAY_SAMPLES;

    if (start < 0) return 0;
    if (start > max_start) return max_start;
    return start;
}

// static draw of plot boundaries, vertical/horizontal grid lines
void drawGrid()
{   
    // draw vertical grids lines for every PLOT_WIDTH / X_DIVS separation
    for (int i = 0; i <= X_DIVS; i++) {
        int x = LEFT_EDGE + i * PLOT_WIDTH / X_DIVS;
        drawVLine(x, PLOT_TOP, PLOT_HEIGHT, GRID_COLOR);
    }

    // draw horizontal grids lines for every PLOT_HEIGHT / Y_DIVS separation
    for (int i = 0; i <= Y_DIVS; i++) {
        int y = PLOT_TOP + i * PLOT_HEIGHT / Y_DIVS;
        drawHLine(LEFT_EDGE, y, PLOT_WIDTH, GRID_COLOR);
    }

    // draw center axes with ticks
    drawVLine(CENTER_X, PLOT_TOP, PLOT_HEIGHT + 1, AXES_COLOR);
    drawHLine(LEFT_EDGE, CENTER_Y, PLOT_WIDTH + 1, AXES_COLOR);

    // x-axis ticks
    for (int i = 0; i < X_DIVS * TICKS_PER_DIV; i++) {
        int x = LEFT_EDGE + i * PLOT_WIDTH / (X_DIVS * TICKS_PER_DIV);
        // int length = (i % TICKS_PER_DIV == 0) ? 10 : 4;
        drawVLine(x, CENTER_Y - TICK_LENGTH / 2, TICK_LENGTH, AXES_COLOR);
    }

    // y-axis ticks
    for (int i = 0; i < Y_DIVS * TICKS_PER_DIV; i++) {
        int y = PLOT_TOP + i * PLOT_HEIGHT / (Y_DIVS * TICKS_PER_DIV);
        // int length = (i % TICKS_PER_DIV == 0) ? 10 : 4;
        drawHLine(CENTER_X - TICK_LENGTH / 2, y, TICK_LENGTH, AXES_COLOR);
    }

}

volatile int t_y;
void drawTrigger(int level) {
    // convert adc val to pixel y coordinate
    t_y = adc_to_y((uint16_t)level, voltage_div_index);

    if (t_y < PLOT_TOP) t_y = PLOT_TOP;
    if (t_y > PLOT_BOTTOM) t_y = PLOT_BOTTOM;

    // Dashed horizontal trigger level line
    // alternate btwn drawing and skipping 8 px
    for (int x = LEFT_EDGE; x < RIGHT_EDGE; x += 16) {
        int width = 8;
        if (x + width > RIGHT_EDGE + 1) {
            width = RIGHT_EDGE + 1 - x;
        }
        drawHLine(x, t_y, width, AXES_COLOR);
    }

    // Right-edge marker pointing into the plot
    drawLine(RIGHT_EDGE,     t_y, RIGHT_EDGE + 7, t_y - 5, AXES_COLOR);
    drawLine(RIGHT_EDGE,     t_y, RIGHT_EDGE + 7, t_y + 5, AXES_COLOR);
    drawLine(RIGHT_EDGE + 7, t_y - 5, RIGHT_EDGE + 7, t_y + 5, AXES_COLOR);  

}

// character array
char screentext[40];

// static draw of labels, units, and divisions
void drawLabels()
{
    sprintf (screentext, "Volts/div: %.2fV", v_div[voltage_div_index]);
    drawTextAscii(LEFT_EDGE, PLOT_BOTTOM+ 10, screentext, TEXT_COLOR, BLACK);

    int shown_time_div_index = time_div_index;
    if (cursor_mode != CURSOR_OFF && measurement_capture_valid) {
        shown_time_div_index = measurement_time_div_index;
    }
    sprintf (screentext, "Time/div: %4dus", time_div_us[shown_time_div_index]);
    drawTextAscii(LEFT_EDGE, PLOT_BOTTOM + 20, screentext, TEXT_COLOR, BLACK);

    sprintf (screentext, "Trigger Level: %.3fV", adc_to_input_v((uint16_t)trigger_level));
    drawTextAscii(RIGHT_EDGE - 200, PLOT_BOTTOM + 10, screentext, TEXT_COLOR, BLACK);

        // draw based on trigger mode
    if (trigger_mode == AUTO_MODE) drawTextAscii(100, 70, "Trigger Mode: Auto", TEXT_COLOR, BLACK);
    if (trigger_mode == NORMAL_MODE) drawTextAscii(100, 70, "Trigger Mode: Normal", TEXT_COLOR, BLACK);
    if (trigger_mode == SINGLE_MODE) {
        if (single_armed) drawTextAscii(100, 70, "Single Armed", TEXT_COLOR, BLACK);
        else drawTextAscii(100, 70, "Single Hold", TEXT_COLOR, BLACK);
        
    }

    // draw based on div mode
    if (div_mode == TIME_DIV_MODE) drawTextAscii(100, 80, "Div Mode: Time/div", TEXT_COLOR, BLACK);
    else drawTextAscii(100, 80, "Div Mode: Volts/div", TEXT_COLOR, BLACK);

    // draw based on position mode
    if (position_mode == HORIZONTAL_POSITION_MODE) drawTextAscii(100, 90, "Position: Horizontal", TEXT_COLOR, BLACK);
    else drawTextAscii(100, 90, "Position: Vertical", TEXT_COLOR, BLACK);

    // labels for cursors/measurement
    if (cursor_mode == CURSORS_LOCKED && !measurement_capture_valid) {
        sprintf(screentext, "Waiting for trace");
    }

    else if (cursor_mode == CURSORS_LOCKED && measurement_result_valid) {
        if (measurement_type == MEASURE_VPP) sprintf(screentext, "Vpp: %.3f V", measurement_result);
        else if (measurement_type == MEASURE_MEAN) sprintf(screentext, "Mean: %.3f V", measurement_result);
        else sprintf(screentext, "Frequency: %.1f Hz", measurement_result);
    }

    else if (cursor_mode == CURSORS_LOCKED && measurement_type == MEASURE_FREQUENCY) {
        sprintf(screentext, "Need 2 rising edges for freq");
    }
    else if (cursor_mode == CURSORS_LOCKED) sprintf(screentext, "Measurement unavailable");

    else if (measurement_type == MEASURE_VPP) sprintf(screentext, "Measure: Vpp");
    else if (measurement_type == MEASURE_MEAN) sprintf(screentext, "Measure: Mean");
    else sprintf(screentext, "Measure: Frequency");

    drawTextAscii(RIGHT_EDGE - 200, PLOT_BOTTOM + 20, screentext, TEXT_COLOR, BLACK);

    // draw based on cursor mode
    if (cursor_mode == CURSOR_OFF) drawTextAscii(100, 100, "Cursors: Off", TEXT_COLOR, BLACK);
    else if (cursor_mode == FIRST_CURSOR) drawTextAscii(100, 100, "Cursors: Moving 1", TEXT_COLOR, BLACK);
    else if (cursor_mode == SECOND_CURSOR) drawTextAscii(100, 100, "Cursors: Moving 2", TEXT_COLOR, BLACK);
    else drawTextAscii(100, 100, "Cursors: Locked", TEXT_COLOR, BLACK);
    
    // draw based on input divider
    if (range_10to1) drawTextAscii(100, 110, "Input Range: 10:1", TEXT_COLOR, BLACK);  
    else drawTextAscii(100, 110, "Input Range: 2:1", TEXT_COLOR, BLACK);

}

// ==================================================
// === toggle25 & serial adc thread 
// ==================================================
//  
static PT_THREAD (protothread_toggle25(struct pt *pt))
{
    PT_BEGIN(pt);

    while(1) {
        // toggle gpio 25
        gpio_put(LED_PIN, !gpio_get(LED_PIN));

        // latest ADC sample after the range switch settles
        if (adc_snapshot_valid && (int32_t)(time_us_32() - range_settle_until_us) >= 0) {
            frontend_adc_val = adc_snapshot[RING_SAMPLES - 1]; // newest sample in buffer
            frontend_v_adc = frontend_adc_val * FRONTEND_VRAIL / 4096.0f;

            if (range_10to1) {
                // U1A output = 0.1*Vin + 0.9*Vb_lo
                frontend_v_in = (frontend_v_adc - 0.9f * FRONTEND_VB_LO) / 0.1f;
                printf("10:1   raw: %4u   U1A: %.3f V   Vin est: %.2f V\n", frontend_adc_val, frontend_v_adc, frontend_v_in);
            }
            else {
                // U1A output = 0.5*Vin + 0.5*Vrail
                frontend_v_in = (frontend_v_adc - 0.5f * FRONTEND_VRAIL) / 0.5f;
                if (frontend_adc_val >= CLIP_HIGH_RAW || frontend_adc_val <= CLIP_LOW_RAW) {
                    printf(" *POTENTIAL CLIPPING* 2:1   raw: %4u   U1A: %.3f V   Vin est: %.2f V\n", frontend_adc_val, frontend_v_adc, frontend_v_in);
                }
                printf(" 2:1   raw: %4u   U1A: %.3f V   Vin est: %.2f V\n", frontend_adc_val, frontend_v_adc, frontend_v_in);
            }
        }

        PT_YIELD_usec(100000);
    } // END WHILE(1)
    // every thread ends with PT_END(pt);
    PT_END(pt);
} // end blink thread

// use static draw functions + dynamically draw waveform & clear 
static PT_THREAD (protothread_draw(struct pt *pt))
{
    PT_BEGIN(pt) ;

    static int x;   
    static int prev_x; 
    static int adc_y;
    static int prev_adc_y;
    static int frame_trigger_level;

    // draw grid and label into curent buffer
    drawGrid();
    drawLabels(); 
    // Copy over current draw buffer
    copy_buffer_to_other();

    while(1) {
        // Wait for a buffer swap
        PT_YIELD_UNTIL(pt, draw_start_signal()) ;

        // handle time/div change
        if (timebase_dirty) {
            timebase_dirty = 0; 
            clip_windows = 0;
            
            // set new sample rate
            set_sample_rate(time_div_index);

            // wait for ring to fill completely with samples at new rate
            uint32_t fill_us = (uint32_t)(1000000.0f * RING_SAMPLES / sample_rate) + 1000u; // extra 1ms buffer
            ring_settle_us = time_us_32() + fill_us; 
        }

        // Snapshot (before drawlabels so labels can reflect range switch)
        copy_adc_ring_snapshot();

        uint32_t now_us = time_us_32();
        int ring_ready = (int32_t)(now_us - ring_settle_us) >= 0; // true when refilled
        int range_stable = (int32_t)(now_us - range_settle_until_us) >= 0;
        if (ring_ready && range_stable && auto_range_check()) {
            ring_ready = 0; // set false if range switch (snapshot happens before)
        }

        // Clear the buffer, redraw grids and labels
        clearLowFrame(0, BLACK) ;
        drawGrid();
        drawLabels(); 

        // save local trigger level for frame 
        frame_trigger_level = trigger_level;
        drawTrigger(frame_trigger_level);

        best_crossing = ring_ready ? trigger_search(frame_trigger_level) : -1;

        // dont draw trace/trigger until enabled
        int display_start = 0;
        int draw_from_capture = 0;
        int draw_trace = 0;
        int show_trigger_marker = 0;
        int trigger_index_in_view = -1;

        int save_new_capture = ring_ready && (best_crossing != -1) && (trigger_mode != SINGLE_MODE || single_armed);

        if (save_new_capture) {
            for (int i = 0; i < RING_SAMPLES; ++i) {
                display_capture[i] = adc_snapshot[i];
            }
            captured_trigger_index = best_crossing; // where trigger occur
            // first sample to display ((PRE_TRIGGER + offset) samples before the trigger) -> center trigger in display window
            display_start = limit_display_start(captured_trigger_index - PRE_TRIGGER + horizontal_offset_samples);
            display_capture_valid = 1;
            draw_from_capture = 1;
            draw_trace = 1;
            show_trigger_marker = 1;

            if (trigger_mode == SINGLE_MODE) {
                single_armed = 0; // -> holds 
            }
        }
        // Auto mode, no crossing, ring ready -> take 256 consecutive sampels from adc_snapshot
        else if (trigger_mode == AUTO_MODE && best_crossing == -1 && ring_ready) {
            display_start = limit_display_start(HORIZONTAL_OFFSET_LIMIT + horizontal_offset_samples);
            draw_trace = 1;
        }
        else if (display_capture_valid) {
            // show saved display_capture, apply horizontal offset and trigger mode
            // Normal and Single Hold keep the last triggered capture
            display_start = limit_display_start(captured_trigger_index - PRE_TRIGGER + horizontal_offset_samples);
            draw_from_capture = 1;
            draw_trace = 1;
            show_trigger_marker = 1;
        }
        else {
            // No triggered capture exists yet in Normal or Single mode.
            drawTextAscii(LEFT_EDGE + 10, PLOT_TOP + 20, "Waiting for trigger / Updating timebase", TEXT_COLOR, BLACK);
        }

        // marker position = trigger ring index - window start 
        if (show_trigger_marker) {
            trigger_index_in_view = captured_trigger_index - display_start;
        }

        // clear when off 
        if (cursor_mode == CURSOR_OFF) {
            measurement_capture_valid = 0;
            measurement_trigger_index = -1;
            measurement_result_valid = 0;
        }
        else if (!measurement_capture_valid && draw_trace) {
            // Freeze the exact displayed window so cursors and the result stay aligned.
            for (int i = 0; i < DISPLAY_SAMPLES; ++i) {
                if (draw_from_capture) { // source as saved çapture
                    measurement_samples[i] = display_capture[display_start + i];
                }
                else { // source as latest snapshot
                    measurement_samples[i] = adc_snapshot[display_start + i];
                }
            }
            measurement_sample_rate = sample_rate;
            measurement_time_div_index = time_div_index;
            measurement_trigger_index = trigger_index_in_view;
            measurement_capture_valid = 1;
        }

        if (cursor_mode != CURSOR_OFF && measurement_capture_valid) {
            draw_trace = 1; // freezes displayed waveform even if new ADC samples arrive
            trigger_index_in_view = measurement_trigger_index;
            show_trigger_marker = (measurement_trigger_index >= 0);
        }

        if (cursor_mode == CURSORS_LOCKED && measurement_capture_valid) {
            calculate_cursor_measurement();
        }
        else {
            measurement_result_valid = 0;
        }

        if (draw_trace) { // actual waveform drawing 
            for (int i = 0; i < DISPLAY_SAMPLES; i++) {
                uint16_t sample;

                // cursor active & frozen window -> use measurement_samples
                if (cursor_mode != CURSOR_OFF && measurement_capture_valid) {
                    sample = measurement_samples[i];
                }
                // saved capture -> use display_capture
                else if (draw_from_capture) {
                    sample = display_capture[display_start + i];
                }
                // use snapshot otherwise
                else { 
                    sample = adc_snapshot[display_start + i];
                }

                // Scale the selected samples across the plot
                x = (int)(LEFT_EDGE + i * ((float)PLOT_WIDTH / (float)(DISPLAY_SAMPLES - 1)));
                adc_y = adc_to_y(sample, voltage_div_index) ;

                if (adc_y < PLOT_TOP) adc_y = PLOT_TOP;
                if (adc_y > PLOT_BOTTOM) adc_y = PLOT_BOTTOM;

                // first sample as pixel
                if (i == 0) {
                    drawPixel(x, adc_y, WAVEFORM_COLOR);
                }
                // connect line to prev sample
                else {
                    drawLine(prev_x, prev_adc_y, x, adc_y, WAVEFORM_COLOR);
                }

                prev_adc_y = adc_y;
                prev_x = x;
            }
        }

        if (show_trigger_marker) {
            if (trigger_index_in_view >= 0 && trigger_index_in_view < DISPLAY_SAMPLES) {
                int marker_x = (int)(LEFT_EDGE + trigger_index_in_view * ((float)PLOT_WIDTH / (DISPLAY_SAMPLES - 1)));

                // downward-pointing trigger marker at the plot top
                drawLine(marker_x - 6, PLOT_TOP - 8, marker_x, PLOT_TOP, AXES_COLOR);
                drawLine(marker_x, PLOT_TOP, marker_x + 6, PLOT_TOP - 8, AXES_COLOR);
                drawLine(marker_x + 6, PLOT_TOP - 8, marker_x - 6, PLOT_TOP - 8, AXES_COLOR);
            }
        }

        // cursors can still move as sample data is frozen, not cursor indices

        // draw vertical line from plot top to bottom for cursor1
        if (cursor_mode >= FIRST_CURSOR) {
            int cursor1_x = (int)(LEFT_EDGE + cursor1_index * ((float)PLOT_WIDTH / (DISPLAY_SAMPLES - 1)));
            drawVLine(cursor1_x, PLOT_TOP, PLOT_HEIGHT + 1, CURSOR1_COLOR);
        }

        // draw vertical line from plot top to bottom for cursor2
        if (cursor_mode >= SECOND_CURSOR) {
            int cursor2_x = (int)(LEFT_EDGE + cursor2_index * ((float)PLOT_WIDTH / (DISPLAY_SAMPLES - 1)));
            drawVLine(cursor2_x, PLOT_TOP, PLOT_HEIGHT + 1, CURSOR2_COLOR);
        }

        if (cursor_mode == CURSORS_LOCKED && measurement_capture_valid && measurement_sample_rate > 0.0f) {
            // distance btwn cursors in samples 
            int sample_separation = cursor2_index - cursor1_index;
            if (sample_separation < 0) sample_separation = -sample_separation;

            float delta_t_seconds = (float)sample_separation / measurement_sample_rate;
            // microsc
            if (delta_t_seconds < 0.001f) sprintf(screentext, "Delta t: %.2f us", delta_t_seconds * 1000000.0f);
            // millsec
            else if (delta_t_seconds < 1.0f) sprintf(screentext, "Delta t: %.3f ms", delta_t_seconds * 1000.0f);
            // sec
            else sprintf(screentext, "Delta t: %.3f s", delta_t_seconds);
            
            // draw in plot center
            int label_x = CENTER_X - ((int)strlen(screentext) * 6) / 2;
            drawTextAscii(label_x, CENTER_Y - 3, screentext, TEXT_COLOR, BLACK);
        }

        // draw 0V marker
        drawTextAscii(LEFT_EDGE - 12, zero_y, "0V", TEXT_COLOR, BLACK);
    }

    PT_END(pt) ;
}

// ========================================
// === core 0 main
// ========================================
int main(){
    //===  start the serial i/o ==================
    stdio_init_all() ;
    // announce the threader version on system reset
    // if there is a seral terminal attached
    printf("\n\rProtothreads RP2350 v1.4\n\r");

    initVGA();

    // GPIO15 drives tied 74HC4053 select pins 11 and 10: low=2:1, high=10:1.
    // Start in 2:1 
    gpio_init(RANGE_PIN);
    gpio_set_dir(RANGE_PIN, GPIO_OUT);
    gpio_put(RANGE_PIN, range_10to1);
    range_settle_until_us = time_us_32() + FRONTEND_SETTLE_US;

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// PWM CONFIGURATION ////////////////////////////
    ////////////////////////////////////////////////////////////////////////
    // Tell GPIO PWM_OUT that it is allocated to the PWM
    gpio_set_function(PWM_OUT, GPIO_FUNC_PWM);

    // Find out which PWM slice is connected to GPIO PWM_OUT (it's slice 2)
    slice_num = pwm_gpio_to_slice_num(PWM_OUT);

    // PWM freq = f_sys / (CLKDIV * WRAPVAL) = 150M / (25 * 6000) = 1kHz 
    pwm_set_wrap(slice_num, WRAPVAL) ;
    pwm_set_clkdiv(slice_num, CLKDIV) ;

    // sets duty cycle to 50% (3000/6000)
    pwm_set_chan_level(slice_num, PWM_CHAN_A, 3000);

    // Start PWM channel
    pwm_set_mask_enabled((1u << slice_num)); 

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// ADC CONFIGURATION ////////////////////////////
    ////////////////////////////////////////////////////////////////////////
    adc_init() ;
    adc_gpio_init(ADC_PIN) ;
    adc_select_input(ADC_MUX) ;

    set_sample_rate(time_div_index);

    // enable ADC FIFO to store sample
    adc_fifo_setup(true, true, 1, false, false); 

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// DMA CONFIGURATION ////////////////////////////
    ////////////////////////////////////////////////////////////////////////
    data_chan = dma_claim_unused_channel(true);

    // Setup the data channel
    dma_channel_config c = dma_channel_get_default_config(data_chan);   // Default configs
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);             // 16-bit txfers
    channel_config_set_read_increment(&c, false);                       // no read incrementing
    channel_config_set_write_increment(&c, true);                       // yes write incrementing
    channel_config_set_dreq(&c, DREQ_ADC);                            
    channel_config_set_ring(&c, true, RING_SIZE_BITS);

    dma_channel_configure(
        data_chan,                 
        &c,                          
        adc_buffer,                          // write address 
        &adc_hw->fifo,                       // initial read address
        dma_encode_endless_transfer_count(), // RP2350 continuous transfer count
        true                                 // start immediately
    );

    // start ADC free-running 
    adc_run(true);

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// GPIO CONFIGURATION ////////////////////////////
    ////////////////////////////////////////////////////////////////////////

    // set up LED gpio 25
    gpio_init(LED_PIN) ;  
    gpio_set_dir(LED_PIN, GPIO_OUT) ;
    gpio_put(LED_PIN, true);

    // setup trigger GPIOs
    gpio_init(TA_PIN);
    gpio_init(TB_PIN);
    gpio_init(TSW_PIN);
    gpio_set_dir((TA_PIN), GPIO_IN);
    gpio_set_dir((TB_PIN), GPIO_IN);
    gpio_set_dir(TSW_PIN, GPIO_IN);
    // Turn on pullup resistors for rotary pins
    gpio_pull_up((TA_PIN));
    gpio_pull_up((TB_PIN));
    gpio_pull_up(TSW_PIN);

    // set up div GPIOs 
    gpio_init(DIV_A_PIN);
    gpio_init(DIV_B_PIN);
    gpio_init(DIV_SW_PIN);
    gpio_set_dir((DIV_A_PIN), GPIO_IN);
    gpio_set_dir((DIV_B_PIN), GPIO_IN);
    gpio_set_dir((DIV_SW_PIN), GPIO_IN);
    // Turn on pullup resistors for rotary pins
    gpio_pull_up((DIV_A_PIN));
    gpio_pull_up((DIV_B_PIN));
    gpio_pull_up((DIV_SW_PIN));

    // set up POS GPIOs
    gpio_init(POS_A_PIN);
    gpio_init(POS_B_PIN);
    gpio_init(POS_SW_PIN);
    gpio_set_dir(POS_A_PIN, GPIO_IN);
    gpio_set_dir(POS_B_PIN, GPIO_IN);
    gpio_set_dir(POS_SW_PIN, GPIO_IN);
    gpio_pull_up(POS_A_PIN);
    gpio_pull_up(POS_B_PIN);
    gpio_pull_up(POS_SW_PIN);

    // set up CUR GPIOs
    gpio_init(CUR_A_PIN);
    gpio_init(CUR_B_PIN);
    gpio_init(CUR_SW_PIN);
    gpio_init(MEAS_SW_PIN);
    gpio_set_dir(CUR_A_PIN, GPIO_IN);
    gpio_set_dir(CUR_B_PIN, GPIO_IN);
    gpio_set_dir(CUR_SW_PIN, GPIO_IN);
    gpio_set_dir(MEAS_SW_PIN, GPIO_IN);
    gpio_pull_up(CUR_A_PIN);
    gpio_pull_up(CUR_B_PIN);
    gpio_pull_up(CUR_SW_PIN);
    gpio_pull_up(MEAS_SW_PIN);

    // enable interrupt
    gpio_set_irq_enabled_with_callback(TA_PIN, GPIO_IRQ_EDGE_FALL, true, &controls_isr );
    gpio_set_irq_enabled(TSW_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(DIV_A_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(DIV_SW_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(POS_A_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(POS_SW_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(CUR_A_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(CUR_SW_PIN, GPIO_IRQ_EDGE_FALL, true);
    gpio_set_irq_enabled(MEAS_SW_PIN, GPIO_IRQ_EDGE_FALL, true);

    // === config threads ========================
    pt_add_thread(protothread_draw);
    pt_add_thread(protothread_toggle25);
    
    // === initalize the scheduler ===============
    pt_schedule_start ;
} // end main

/**
 * HARDWARE CONNECTIONS (Pico 2 physical header pins)
 *
 *   - Battery positive -> VSYS (pin 39)
 *   - Battery negative and common ground -> GND (pin 38)
 *   - 3V3(OUT) (pin 36) -> 3.3 V rail
 *
 *   - Potentiometer wiper -> GP28 / ADC2 (pin 34)
 *   - Raw EMG signal -> GP27 / ADC1 (pin 32)
 *   - Processed EMG signal -> GP26 / ADC0 (pin 31)
 *   - GP12 (pin 16) -> I2C0 SDA for the MPU6050 and MAX30102
 *   - GP13 (pin 17) -> I2C0 SCL for the MPU6050 and MAX30102
 *
 *   - GP20 (pin 26) -> Red LED PWM
 *   - GP19 (pin 25) -> Green LED PWM
 *   - GP18 (pin 24) -> Blue LED PWM
 *   - GP17 (pin 22) -> Buzzer
 *   - GP15 (pin 20) -> Active-low exercise button
 *   - RUN (pin 30) -> momentary reset to GND (pin 28). Two quick resets
 *     enter the BOOTSEL bootloader.
 */

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/time.h"
#include "pico/stdio_uart.h"
#include "hardware/pwm.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/adc.h"
#include "hardware/pio.h"
#include "hardware/i2c.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"
// Include custom libraries
#include "mpu6050.h"
#include "ppg_bridge.h"
#include "pt_cornell_rp2040_v1_4.h"

#include "core1.h"

#define R_PIN 20
#define G_PIN 19
#define B_PIN 18
#define BUZZER_PIN 17

// PWM wrap value and clock divide value
// For a CPU rate of 150 MHz, this gives
// a PWM frequency of 1 kHz.
#define WRAPVAL 255
#define CLKDIV 25.0f

// Active-low exercise button.
#define EXERCISE_BUTTON 15

//UART baud rate increased from default 11520 to enable 
//more frequent serial transmissions for sampling emg at 1.33kHz
#define EMG_UART_BAUD_RATE 460800
//emg data buffer is defined as a 256-slot array
#define EMG_QUEUE_CAPACITY 256
//750us corresponds to a sampling frequency of 1.33kHz
#define EMG_SAMPLE_INTERVAL_US 750

//flag for valid exercise button press 
volatile int exercise_press_pending = 0;
//variable to hold fsm state 
unsigned int state = 0;
//store time_us_32 second time for button presses
static uint32_t prev_press_time;
//default setpoints
volatile int fatigue_setpoint = 50;
//state 1 setpoint that is locked after state transition from 1->4
volatile int active_setpoint = 100;

//score is a placeholder variable for fatigue_percent between 0-100 from core1, or -1 if invalid 
uint8_t score; 
volatile int fatigue_percent = -1;
//store time_us_32 second time for button presses
uint32_t time_since_valid_exercise_press;
//store time_us_64 second time since calibration started
static uint64_t calibration_started_us;

// Variable to hold PWM slice number
uint slice_num;
// 0 is no color, 3 is red, 2 is yellow, 1 is green
//number for pending buzzes is used for buzzing buzzer, when initalized to 2 buzzer buzzes once
static unsigned int pending_buzzes;
volatile int color;
volatile int prev_color;

// Variables to hold duty cycle for LED colors
volatile int red_duty = 0;
volatile int blue_duty = 0;
//LED flashed green on reset
volatile int green_duty = 255;

// Arrays in which raw measurements will be stored
fix15 acceleration[3], gyro[3];

// Shared function for imu_thread and ppg+thread and emg_send_thread 
// Sends type, timestamp and data via UART peripheral
static void send_frame(uint8_t type, uint64_t time_us,
                       const void *payload, size_t payload_size)
{
    // Put the type first, then the timestamp in microseconds, then the data.
    uint8_t frame[1 + sizeof(time_us) + 6 * sizeof(int32_t)];
    frame[0] = type;
    memcpy(frame + 1, &time_us, sizeof(time_us));
    memcpy(frame + 1 + sizeof(time_us), payload, payload_size);

    // Sends frame to Core 1 
    core1_submit_frame(type, time_us, payload, payload_size);

    // Copy bytes until it find a zero, then skips the zero and start a new group of data
    // The first byte of each group is the number of copied bytes plus one
    uint8_t encoded[sizeof(frame) + 2];
    size_t code_index = 0;
    size_t next = 1;
    for (size_t i = 0; i < 1 + sizeof(time_us) + payload_size; ++i)
    {
        if (frame[i] == 0)
        {
            // Finish this group and reserve a length byte for the next one.
            encoded[code_index] = next - code_index;
            code_index = next++;
        }
        else
        {
            encoded[next++] = frame[i];
        }
    }
    // Fill in the frames length, add the end marker, and sends packet
    encoded[code_index] = next - code_index;
    encoded[next++] = 0;
    uart_write_blocking(uart_default, encoded, next);
}

//imu thread calls on driver-defined mpu6050_read_raw which returns both gyro and accelerometer data 
static PT_THREAD(imu_thread(struct pt *pt))
{
    PT_BEGIN(pt);
    //yeilds for 10ms ~100Hz frequency
    PT_YIELD_usec(1e4);

    fix15 axes[6];
    mpu6050_read_raw(axes, axes + 3);
    //calls on send_frame to send data to core1 and UART channel for serial print 
    send_frame('I', time_us_64(), axes, sizeof(axes));

    PT_END(pt);
}

//led_thread is responsible for illuminating LED in state 4, 2 
static PT_THREAD(led_thread(struct pt *pt))
{
    PT_BEGIN(pt);
    //yeilds for100ms ~10 Hz
    PT_YIELD_usec(1e5);

    int green_level;
    int red_level;
    int blue_level;

    //if in exercise state then read fatigue_percent value from core1
    if (state != 4) {
        fatigue_percent = -1;
    } else if (core1_read_fatigue(&score)) {
        fatigue_percent = (int)score; //convert score to a integer 
    }
    if (fatigue_percent == -1) //if invalid, do not illumiate LED
    {
        green_level = 0;
        red_level = 0;
        color = 0;
    }
    else if (fatigue_percent < active_setpoint / 2) 
    //if fatigue score is less than half of the fatigue setpoint, set LED to green (WRAPVAL), color =1 corresponds to green
    { // Green
        green_level = WRAPVAL;
        red_level = 0;
        color = 1;
    }
    else if (fatigue_percent < active_setpoint)
    { //if fatigue score is less than the fatigue setpoint set LED to yellow (red and green), color =2 corresponds to yellow
        green_level = WRAPVAL;
        red_level = WRAPVAL;
        color = 2;
    }
    else
    { // if fatigue setpoint equals fatigue percent set LED to red, color =3 corresponds to red
        green_level = 0;
        red_level = WRAPVAL;
        color = 3;
    }

    if (state == 2) 
    //if in calibration state, and at least 4.8ms of rest have passed, set LED to blue
    {
        if (time_us_64() - calibration_started_us < CORE1_CALIBRATION_REST_US)
        {
            blue_level = WRAPVAL;
        }
        else
        {
            blue_level = 0;
        }
    }
    else //if not in calibration state set LED channel to 0
    {
        blue_level = 0;
    }
//if in finish state keep LED red until transitioning to state 3
    if (state == 5) {
        red_level = WRAPVAL;
        blue_level = 0;
        green_level = 0;
        color = 3;
    }
//send pwm across red, green and blue channels
    pwm_set_chan_level(1, PWM_CHAN_A, blue_level);  // Blue level
    pwm_set_chan_level(1, PWM_CHAN_B, green_level); // Green channel
    pwm_set_chan_level(2, PWM_CHAN_A, red_level);   // Red channel

    //if color has changed increase pending_buzzes to color variable (green = 1, yellow = 2, red = 3)
    if (color != prev_color) {
        pending_buzzes += color;
        prev_color = color;
    }

    PT_END(pt);
}

typedef struct
{
    uint64_t time_us;
    uint32_t readings; // Raw and signal in bits 0-23, state in bits 26-28.
    //state is required because it tells core1 if it is calibration or exercise data
} emg_sample_t;

static emg_sample_t emg_queue[EMG_QUEUE_CAPACITY]; //256
static volatile unsigned int emg_head;
static volatile unsigned int emg_tail;
static volatile uint32_t emg_dropped; 
//counts how many scheduled EMG sampels were skipped because the buffer was full

// Read both EMG channels every 750 us from the timer interrupt.
static bool capture_emg(struct repeating_timer *timer)
{
    uint64_t now = time_us_64();
    // Wrap back to slot 0 at the end of the queue.
    unsigned int next = (emg_head + 1) % EMG_QUEUE_CAPACITY;
    // If the next slot would catch the tail, count the drop and keep the timer running.
    if (next == emg_tail)
    {
        ++emg_dropped;
        return true;
    }

    // ADC0 reads processed EMG and ADC1 reads raw EMG.
    adc_select_input(0);
    uint32_t signal = adc_read();
    adc_select_input(1);
    uint32_t raw = adc_read();

    // Save the timestamp, both readings, and the current state in one queue entry.
    emg_queue[emg_head] = (emg_sample_t){
        .time_us = now,
        // used to hold exercise, fatigue button values
        .readings = raw | (signal << 12) | ((state & 7u) << 26) | (1u << 29),
    };
    // Move the head after the entry is ready to read.
    emg_head = next;
    return true;
}
//emg send thread takes captured emg data and sends the queue to the uart peripheral
static PT_THREAD(emg_send_thread(struct pt *pt))
{
    PT_BEGIN(pt);
    // Wait until the timer puts a sample in the queue.
    PT_YIELD_UNTIL(pt, emg_head != emg_tail);

    // Pause interrupts while taking the oldest sample and clearing the drop count.
    uint32_t irq_state = save_and_disable_interrupts();
    emg_sample_t sample = emg_queue[emg_tail];
    emg_tail = (emg_tail + 1) % EMG_QUEUE_CAPACITY;
    uint32_t dropped = emg_dropped;
    emg_dropped = 0;
    // Let the timer keep collecting samples while this thread sends over UART.
    restore_interrupts(irq_state);

    // Send the sample as an E frame and report any dropped samples in a D frame.
    send_frame('E', sample.time_us, &sample.readings, sizeof(sample.readings));
    if (dropped)
    {
        send_frame('D', sample.time_us, &dropped, sizeof(dropped));
    }
    PT_END(pt);
}

//Buzzer protothread either turns on and off the buzzer thread for the 
//corresponding number of "pending buzzes"
static PT_THREAD(buzzer_thread(struct pt *pt))
{
    PT_BEGIN(pt);
    PT_YIELD_UNTIL(pt, pending_buzzes > 0);
    --pending_buzzes;
    gpio_put(BUZZER_PIN, true);
    PT_YIELD_usec(120000);
    //yeild of 120ms between on/off
    gpio_put(BUZZER_PIN, false);
    PT_YIELD_usec(120000);

    PT_END(pt);
}

//potentiometer thread does an analog read on the potentiometer state  
static PT_THREAD(potentiometer_thread(struct pt *pt))
{
    PT_BEGIN(pt);
    //disable interrupts to ensure that analog select input and analog read are 
    //not discontinous due to an irq 
    uint32_t irq_state = save_and_disable_interrupts();
    adc_select_input(2);
    uint16_t pot_raw = adc_read();
    restore_interrupts(irq_state);
    //converts fatigue setpoint to an 0-100 integer 
    fatigue_setpoint = (pot_raw * 100u + 2047u) / 4095u;
    //yeilds every 10ms ~100Hz
    PT_YIELD_usec(10000);
    PT_END(pt);
}

//ppg thread uses PPG_poll function in MAX30102 driver to collect 16 samples every 100 Hz
static PT_THREAD(ppg_thread(struct pt *pt))
{
    static ppg_sample_t samples[16];
    PT_BEGIN(pt);
    //yeilds every 10ms ~100Hz
    PT_YIELD_usec(10000);

    // Raw red/IR ADC counts straight from the MAX30102 FIFO (100 Hz).
    int n = ppg_poll(samples, 16);
    for (int i = 0; i < n; i++)
    {
        uint32_t readings[] = {samples[i].red, samples[i].ir};
        send_frame('P', samples[i].t_us, readings, sizeof(readings));
    }
    if (n < 0) //if no samples return, return status to ppg via I2C write
    {
        uint8_t status = 1;
        send_frame('S', time_us_64(), &status, sizeof(status));
    }

    PT_END(pt);
}

//fsm thread is responsible for basic transition state logic from calibrate, exercise and waiting for various button presses 
static PT_THREAD(fsm_thread(struct pt *pt))
{
    // FSM corredponding to mute/unmute
    PT_BEGIN(pt);
    switch (state)
    {
        // init state no calibration has happeded
    case 0:
        // if press exercise, go to num button press state (looking for second falling edge on num button press)
        if (exercise_press_pending)
        {
            exercise_press_pending = 0;
            state = 1;
            core1_set_state(state, time_us_64());
            time_since_valid_exercise_press = time_us_32();
        }
        break;
    // intermediate state between mute and unmute (num button press)
    // decide between if going into calibrate or going into begin exercise
    case 1: {
        //calculate how much time has bassed since last press of exercise button 
        uint32_t elapsed = time_us_32() - time_since_valid_exercise_press;
        //acknowledge double click if thwo clicks have happened in less than half a second
        if (exercise_press_pending && elapsed < 500000u) {
            //clear exercise press pending
            exercise_press_pending = 0;
            //transition to calibration state
            state = 2;
            //store time at whcih calibration started, and send to core0 to ensure that we calibrate for at least 20ms
            calibration_started_us = time_us_64();
            core1_set_state(state, calibration_started_us);
        } else if (elapsed >= 500000u) {
            //if more than 500ms between button presses then return to state 0 (init)
            exercise_press_pending = 0;
            if (core1_is_calibrated()) {
                //if core is already calibrated, then transition to state 4 (exercise)
                active_setpoint = fatigue_setpoint;
                //lock active setpoint
                fatigue_percent = -1;
                state = 4;
            } else {
                state = 0;
                //if not calibrated, then return to state 0
            }
            //send state to core1
            core1_set_state(state, time_us_64());
        }
        break;
    }
    // unmute state
    case 2:
        // calibrate state when state = 3 run calibration procedure by recording data for user
        // until falling edge of exercise button
        if (exercise_press_pending)
        {
            // calibration data collection complete, enter calibrated state
            state = 3;
            core1_set_state(state, time_us_64());
            //send state back to core1
            exercise_press_pending = 0;
        }
        break;
    // calibrated state
    case 3:
    //wait until a valid single click to proceed to state 1
        if (exercise_press_pending)
        {
            state = 1;
            core1_set_state(state, time_us_64());
            exercise_press_pending = 0;
            //store time
            time_since_valid_exercise_press = time_us_32();
        }
        break;
    // exercise state
    case 4:
    //if a new returned fatigue score from core1 is greater than the active setpoint move to state5
        if ((core1_read_fatigue(&score) ? (int)score : -1) >= active_setpoint){
            state = 5;
            core1_set_state(state, time_us_64());
        }
        break;
    case 5:
    //if exercise button is pressed, clear press adn move to state 3
        if (exercise_press_pending){
            exercise_press_pending = 0;
            state = 3;
            core1_set_state(3, time_us_64());
        }
        break;
    }
    //yeild 10ms (~100Hz)
    PT_YIELD_usec(10000);
    PT_END(pt);
}

//button irq is called on falling edge of exercise button
static void button_irq(uint gpio, uint32_t event_mask)
{
    if (gpio == EXERCISE_BUTTON && (event_mask & GPIO_IRQ_EDGE_FALL))
    {
        uint32_t now = time_us_32();
        //software debouncing rejects any presses within 10ms of previous press
        if (now - prev_press_time > 10000u)
        {
            exercise_press_pending = 1;
            prev_press_time = now;
        }
    }
}

int main()
{
    // initalized system clock
    set_sys_clock_khz(150000, true);

    // Initialize stdio
    stdio_init_all();

    // Match the UART line rate used by the Debug Probe's serial port.
    stdio_uart_init_full(uart_default, EMG_UART_BAUD_RATE,
                         PICO_DEFAULT_UART_TX_PIN, PICO_DEFAULT_UART_RX_PIN);

    // initialize core 1
    core1_start();
    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// I2C CONFIGURATION ////////////////////////////
    i2c_init(I2C_CHAN, I2C_BAUD_RATE);
    gpio_set_function(SDA_PIN, GPIO_FUNC_I2C);
    gpio_set_function(SCL_PIN, GPIO_FUNC_I2C);

    // MPU6050 initialization
    mpu6050_reset();
    mpu6050_read_raw(acceleration, gyro);

    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// ADC CONFIGURATION ////////////////////////////
    adc_init();
    //intialized adcs for emg raw, signal and potentiometer
    adc_gpio_init(26);
    adc_gpio_init(27);
    adc_gpio_init(28);
    ////////////////////////////////////////////////////////////////////////
    ///////////////////////// PWM CONFIGURATION ////////////////////////////
    ////////////////////////////////////////////////////////////////////////
    // Tell GPIO's 18, 19, 20 that they allocated to the PWM
    gpio_set_function(R_PIN, GPIO_FUNC_PWM);
    gpio_set_function(B_PIN, GPIO_FUNC_PWM);
    gpio_set_function(G_PIN, GPIO_FUNC_PWM);

    // for GPIO that was accidently shorted to ground on perf board so it is not floating
    gpio_init(6);
    gpio_set_dir(6, GPIO_IN);
    gpio_disable_pulls(6);

    prev_press_time = time_us_64();
    state = 0;

    // Use the internal pull-up for the active-low exercise button.
    gpio_init(EXERCISE_BUTTON);
    gpio_set_dir(EXERCISE_BUTTON, GPIO_IN);
    gpio_pull_up(EXERCISE_BUTTON);
    gpio_set_irq_enabled_with_callback(EXERCISE_BUTTON, GPIO_IRQ_EDGE_FALL, true, button_irq);

    // Find out which PWM slice is connected to GPIO 4 (it's slice 2, same for 4)
    // slice_num = pwm_gpio_to_slice_num(PWM_OUT);

    // This section configures the period of the PWM signals
    pwm_set_wrap(1, WRAPVAL);
    pwm_set_clkdiv(1, CLKDIV);

    pwm_set_wrap(2, WRAPVAL);
    pwm_set_clkdiv(2, CLKDIV);

    // This sets duty cycle
    // blue
    pwm_set_chan_level(1, PWM_CHAN_A, blue_duty);
    // green
    pwm_set_chan_level(1, PWM_CHAN_B, green_duty);
    // red
    pwm_set_chan_level(2, PWM_CHAN_A, red_duty);

    // Start the channel
    pwm_set_mask_enabled((1u << 1) | (1u << 2));

    //intialized gpio output for buzzer
    gpio_init(BUZZER_PIN);
    gpio_set_dir(BUZZER_PIN, GPIO_OUT);

    //intialize all threads to scheudler
    pt_add_thread(imu_thread);
    pt_add_thread(led_thread);
    pt_add_thread(buzzer_thread);
    pt_add_thread(potentiometer_thread);
    pt_add_thread(emg_send_thread);
    pt_add_thread(fsm_thread);
    //only add ppg thread if sda/scl pins are intialized (good hardware connection)
    if (ppg_init(SDA_PIN, SCL_PIN))
    {
        pt_add_thread(ppg_thread);
    }
    else
    {
        //send error message to ppg device
        uint8_t status = 2;
        send_frame('S', time_us_64(), &status, sizeof(status));
    }

    static struct repeating_timer emg_timer;

    // Start an EMG sample every 750 us. The minus sign sets the time
    // between the start of one sample and the start of the next.
    if (!add_repeating_timer_us(-EMG_SAMPLE_INTERVAL_US, capture_emg, NULL, &emg_timer))
    {
        // Tell the serial logger that the EMG timer failed to start.
        uint8_t status = 3;
        send_frame('S', time_us_64(), &status, sizeof(status));
    }
    //initalized state to init state for fsm logic
    core1_set_state(0, time_us_64());
    //schedule threads 
    pt_schedule_start;
}

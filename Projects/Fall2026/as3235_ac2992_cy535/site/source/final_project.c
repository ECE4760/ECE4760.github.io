/**
 * V. Hunter Adams
 * DDS of sine wave on MCP4822 DAC w/ ISR
 * 
 * Modified example code from Raspberry Pi
 * Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
   GPIO 5 (pin 7) Chip select
   GPIO 6 (pin 9) SCK/spi0_sclk
   GPIO 7 (pin 10) MOSI/spi0_tx
   GPIO 2 (pin 4) GPIO output for timing ISR
   3.3v (pin 36) -> VCC on DAC 
   GND (pin 3)  -> GND on DAC 
 */

#include <stdio.h>
#include <math.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/timer.h"
#include "hardware/irq.h"
#include "hardware/spi.h"
#include "hardware/i2c.h"
#include "hardware/adc.h"
#include "hardware/sync.h"

#include "pt_cornell_rp2040_v1_4.h"


#include "kick.h" //kick sound
#include "snare.h"
#include "closed_hat.h"
#include "open_hat.h"
#include "clap.h"
#include "low_tom.h"
#include "high_tom.h"
#include "crash.h"

#include "piano.h"
#include "guitar.h"
#include "saxophone.h"

#define SOUND_NUM 8
#define INSTRUMENT_NUM 3


#define LED_PIN 25
#define KEYPAD_SDA 18 //Green - pin 17
#define KEYPAD_SCL 19 // Yellow - pin 16
#define KEYPAD_INT 16 // Brown - pin 20


#define KEYPAD_ADDR 0x2E //address of the keypad

// Low-level alarm infrastructure we'll be using
#define ALARM_NUM 0
#define ALARM_IRQ timer_hardware_alarm_get_irq_num(timer_hw, ALARM_NUM)

//DDS parameters
#define Fs 50000
#define DELAY 20 // 1/Fs (in microseconds)

// Volume
static volatile int volume_level = 2;

// INSTRUMENT VARIABLES

static volatile bool instrument_requested[INSTRUMENT_NUM] = {false};
static bool instrument_playing[INSTRUMENT_NUM] = {false};

static uint32_t instrument_position[INSTRUMENT_NUM] = {0};
static uint32_t instrument_step[INSTRUMENT_NUM] = {4096, 4096, 4096};
static uint32_t requested_step[INSTRUMENT_NUM] = {4096, 4096, 4096};

static volatile uint32_t selected_instrument_step = 4096;

// INSTRUMENT VARIABLES

//ADC

#define ADC_PIN 26
#define ADC_MUX 0

//ADC

// LOOPER VARIABLES //

#define LOOPER_NUM 4
#define MAX_LOOP_EVENTS 20

bool looper_enabled[4] = {false};
bool looper_playing[4] = {false};

uint8_t looper_order[4][20] = {{0}};
uint64_t looper_time_between[4][20] = {{0}};
uint32_t looper_pitch[4][20] = {{0}};

uint8_t looper_current_index[4] = {0};
uint8_t playback_index[4] = {0};

uint64_t loop_duration[4] = {0};
uint64_t recording_start_time[4] = {0};
uint64_t playback_last_time[4] = {0};

// LOOPER VARIABLES //


static const uint16_t *sound_data[SOUND_NUM] = {
    kick_samples,
    snare_samples,
    closed_hat_samples, 
    open_hat_samples,
    clap_samples,
    low_tom_samples,
    high_tom_samples,
    crash_samples
};
// number of samples
static uint32_t sound_length[SOUND_NUM] = {
    [0] = KICK_NUM_SAMPLES,
    [1] = SNARE_NUM_SAMPLES,
    [2] = CLOSED_HAT_NUM_SAMPLES,
    [3] = OPEN_HAT_NUM_SAMPLES,
    [4] = CLAP_NUM_SAMPLES,
    [5] = LOW_TOM_NUM_SAMPLES,
    [6] = HIGH_TOM_NUM_SAMPLES,
    [7] = CRASH_NUM_SAMPLES,
};

static const uint16_t *instrument_data[INSTRUMENT_NUM] = {
    piano_samples,
    guitar_samples,
    saxophone_samples
};

static const uint32_t instrument_length[INSTRUMENT_NUM] = {
    PIANO_NUM_SAMPLES,
    GUITAR_NUM_SAMPLES,
    SAXOPHONE_NUM_SAMPLES
};


#define NUM_NOTES 13

const char *note_names[NUM_NOTES] = {
    "C4", "C#4", "D4", "D#4",
    "E4", "F4", "F#4", "G4",
    "G#4", "A4", "A#4", "B4", "C5"
};

const uint32_t note_steps[NUM_NOTES] = {
    4871, 5161, 5468, 5793,
    6137, 6502, 6889, 7298,
    7732, 8192, 8679, 9195, 9742
};


// if a button requested the sound (button was pressed)
static volatile bool requested[SOUND_NUM] = {false};

// where in the sample you are
static uint32_t sample_index[SOUND_NUM] = {0};

// check if each button is playing
static bool playing[SOUND_NUM] = {false};

static uint64_t led_off_time[16] = {0};

// SPI data
uint16_t DAC_data ; // output value

//DAC parameters
// A-channel, 1x, active
#define DAC_config_chan_A 0b0011000000000000
// B-channel, 1x, active
#define DAC_config_chan_B 0b1011000000000000

//SPI configurations
#define PIN_MISO 4
#define PIN_CS   5
#define PIN_SCK  6
#define PIN_MOSI 7
#define SPI_PORT spi0


//GPIO for timing the ISR
#define ISR_GPIO 2

// Alarm ISR
static void alarm_irq(void) {

    // Assert a GPIO when we enter the interrupt
    gpio_put(ISR_GPIO, 1) ;

    // Clear the alarm irq
    hw_clear_bits(&timer_hw->intr, 1u << ALARM_NUM);

    // Reset the alarm register
    timer_hw->alarm[ALARM_NUM] = timer_hw->timerawl + DELAY ;

    int32_t mixed_sample = 0;
    for (int i = 0; i < SOUND_NUM; i++){
        if (requested[i]) {
            requested[i] = false;
            sample_index[i] = 0; 
            playing[i] = true;
        }
        if (!playing[i]) {
            continue;
        }

        mixed_sample += (int32_t) sound_data[i][sample_index[i]] - 2048;

        sample_index[i] ++;

        if (sample_index[i] >= sound_length[i]) {
            playing[i] = false;
        }
    }

    for (int i = 0; i < INSTRUMENT_NUM; i++) {

        if (instrument_requested[i]) {
            instrument_requested[i] = false;
            instrument_position[i] = 0;
            instrument_step[i] = requested_step[i];

            instrument_playing[i] = true;
        }
        if (!instrument_playing[i]) {
            continue;
        }
        uint32_t index = instrument_position[i] >> 12;

        if (index < instrument_length[i]) {
            mixed_sample +=
                (int32_t)instrument_data[i][index] - 2048;

            instrument_position[i] += instrument_step[i];
        } else {
            instrument_playing[i] = false;
        }
    }
    mixed_sample = (mixed_sample * volume_level) / 8;
    mixed_sample += 2048;

    if (mixed_sample > 4095){
        mixed_sample = 4095;
    }
    if (mixed_sample < 0){
        mixed_sample = 0;
    } 

    DAC_data = DAC_config_chan_B | mixed_sample;
    spi_write16_blocking(SPI_PORT, &DAC_data, 1);

    gpio_put(ISR_GPIO, 0);
}

bool read_val(int reg, uint8_t *data, int len, int delay){
    uint8_t command[2] = {0x10, reg}; // it can only occupy 2 bytes (so not ints)

    int written = i2c_write_timeout_us(i2c1, KEYPAD_ADDR, command, 2, false, 10000);
    if (written != 2){
        return false; //failed transmission
    }
    sleep_us(delay);
    int received = i2c_read_timeout_us(i2c1, KEYPAD_ADDR, data, len, false, 10000);
    return received == len; // expected to be true
}

bool keypad_led_init(void) {
    uint8_t pin_cmd[] = {0x0E, 0x01, 0x03};
    uint8_t length_cmd[] = {0x0E, 0x03, 0x00, 0x30};
    int a = i2c_write_timeout_us(i2c1, KEYPAD_ADDR, pin_cmd, 3, false, 10000);
    int b = i2c_write_timeout_us(i2c1, KEYPAD_ADDR, length_cmd, 4, false, 10000);

    return a==3 && b == 4;
}

void keypad_set_led(uint8_t button, bool on){
    if (button >= 16){
        return;
    }
    uint16_t offset = button * 3; // each led is 3 bytes
    int green = 0;
    if (on){
        green = 20;
    }
    else {
        green = 0;
    }
    uint8_t cmd[] = {0x0E,0x04, (uint8_t) (offset >> 8), (uint8_t) (offset), green, 0, 0};

    int written = i2c_write_timeout_us(i2c1, KEYPAD_ADDR, cmd, 7, false, 10000);
    if (written != 7){
        return;
    }
    uint8_t show_cmd[] = {0x0E, 0x05};
    i2c_write_timeout_us(i2c1, KEYPAD_ADDR, show_cmd, 2, false, 10000);
}

static PT_THREAD(protothread_keypad(struct pt *pt)) {
    PT_BEGIN(pt);

    static uint8_t count;
    static uint8_t events[32];
    static int n;

    while (1){
        count = 0;
        if (read_val(0x04, &count, 1, 500) && count > 0){
            if (count > 30){
                count = 30;
            }
            n = count + 2;
            if (read_val(0x10, events, n, 1000)){
                for (int i = 0 ; i < n; i++){
                    int key = (events[i] >> 2) & 0x3F;
                    int edge = events[i] & 0x03;
                    if (edge == 3 && key / 8 < 4 && key % 8 < 4){
                        int button = (key/8) * 4 + (key % 8);
                        printf("Button %d\n", button);

                        if (button >= 12 && button <= 15) {
                            int l = button - 12;

                            if (!looper_enabled[l] && !looper_playing[l]) {
                                looper_enabled[l] = true;
                                looper_current_index[l] = 0;
                                recording_start_time[l] = time_us_64();
                                keypad_set_led(button, true);
                            }

                            else if (looper_enabled[l]) {
                                looper_enabled[l] = false;
                                loop_duration[l] = time_us_64() - recording_start_time[l];
                                looper_playing[l] = (looper_current_index[l] > 0);

                                playback_index[l] = 0;
                                playback_last_time[l] = time_us_64();

                                keypad_set_led(button, looper_playing[l]);
                            }

                            else {
                                looper_playing[l] = false;
                                keypad_set_led(button, false);
                            }
                        }

                        else if (button < SOUND_NUM){
                            keypad_set_led(button, true);
                            led_off_time[button] = time_us_64() + 100000;
                            requested[button] = true;
                        }

                        else if (button >= 8 && button <= 10){
                            int instrument = button - 8;
                            uint32_t flags = save_and_disable_interrupts();

                            requested_step[instrument] = selected_instrument_step;
                            instrument_requested[instrument] = true;

                            restore_interrupts(flags);

                            keypad_set_led(button, true);
                            led_off_time[button] = time_us_64() + 100000;
                        }

                        else if (button == 11) {
                            volume_level++;

                            if (volume_level > 4) {
                                volume_level = 0;
                            }

                            printf("Volume level: %d\n", volume_level);
                        }

                        if (button < 11) {
                            uint64_t now = time_us_64();

                            for (int l = 0; l < 4; l++) {
                                if (looper_enabled[l] && looper_current_index[l] < 20) {

                                    int j = looper_current_index[l];

                                    looper_order[l][j] = button;
                                    looper_time_between[l][j] = now - recording_start_time[l];
                                    looper_pitch[l][j] = (button >= 8) ? selected_instrument_step : 0;

                                    looper_current_index[l]++;
                                }
                            }
                        }
                    }
                }
            }
        }

        for (int i = 0; i < 16; i++) {
            if (led_off_time[i] != 0 &&
                time_us_64() >= led_off_time[i]) {

                keypad_set_led(i, false);
                led_off_time[i] = 0;
            }
        }

        for (int l = 0; l < 4; l++) {
            if (!looper_playing[l] ||
                looper_current_index[l] == 0 ||
                loop_duration[l] == 0) {
                continue;
            }

            uint64_t elapsed = time_us_64() - playback_last_time[l];

            if (elapsed >= loop_duration[l]) {
                uint64_t completed_loops = elapsed / loop_duration[l];
                playback_last_time[l] += completed_loops * loop_duration[l];
                playback_index[l] = 0;

                elapsed = time_us_64() - playback_last_time[l];
            }

            while (playback_index[l] < looper_current_index[l] &&
                   elapsed >= looper_time_between[l][playback_index[l]]) {

                uint8_t button = looper_order[l][playback_index[l]];

                if (button < SOUND_NUM) {
                    requested[button] = true;
                }

                else if (button >= 8 && button <= 10) {
                    int instrument = button - 8;

                    uint32_t flags = save_and_disable_interrupts();

                    requested_step[instrument] = looper_pitch[l][playback_index[l]];
                    instrument_requested[instrument] = true;

                    restore_interrupts(flags);
                }

                playback_index[l]++;
            }
        }

        PT_YIELD_usec(10000);
    }
    PT_END(pt);
}

//ADC Protothread
static volatile uint16_t slide_val = 0;

static PT_THREAD(protothread_slide(struct pt *pt))
{
    PT_BEGIN(pt);

    while (1) {
        slide_val = adc_read();
        int note = ((uint32_t)(4095 - slide_val) * NUM_NOTES) / 4096;

        selected_instrument_step = note_steps[note];
        PT_YIELD_usec(10000);
    }

    PT_END(pt);
}
int main() {
    // Initialize stdio
    stdio_init_all();
    printf("Hello, DAC!\n");

    // Initialize SPI channel (channel, baud rate set to 20MHz)
    spi_init(SPI_PORT, 20000000) ;
    // Format (channel, data bits per transfer, polarity, phase, order)
    spi_set_format(SPI_PORT, 16, 0, 0, 0);

    // Setup the ISR-timing GPIO
    gpio_init(ISR_GPIO) ;
    gpio_set_dir(ISR_GPIO, GPIO_OUT);
    gpio_put(ISR_GPIO, 0) ;

    // Map SPI signals to GPIO ports
    gpio_set_function(PIN_MISO, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_CS, GPIO_FUNC_SPI) ;

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, 0);

    // Enable the interrupt for the alarm (we're using Alarm 0)
    hw_set_bits(&timer_hw->inte, 1u << ALARM_NUM) ;
    // Associate an interrupt handler with the ALARM_IRQ
    irq_set_exclusive_handler(ALARM_IRQ, alarm_irq) ;
    // Enable the alarm interrupt
    irq_set_enabled(ALARM_IRQ, true) ;
    // Write the lower 32 bits of the target time to the alarm register, arming it.
    timer_hw->alarm[ALARM_NUM] = timer_hw->timerawl + DELAY ;

    i2c_init(i2c1, 100000);

    gpio_set_function(KEYPAD_SDA, GPIO_FUNC_I2C);
    gpio_set_function(KEYPAD_SCL, GPIO_FUNC_I2C);

    gpio_pull_up(KEYPAD_SDA);
    gpio_pull_up(KEYPAD_SCL);
    
    sleep_ms(100);

    //ADC initialize
    adc_init();
    adc_gpio_init(ADC_PIN);
    adc_select_input(ADC_MUX);

    if (!keypad_led_init()) {
        printf("Failed to initialize keypad LEDs\n");
    }
    else{
        for (int i = 0; i < 16; i++) {
            keypad_set_led(i, false); // turn all off by default
        }
    }

    //configure buttons
    for (int i = 0 ; i < 16; i++){
        uint8_t key = (i/4)*8 + (i%4);
        uint8_t command[4] = {0x10,0x01,key,0x11}; // tells the keypad to record events for that key
        int result = i2c_write_timeout_us(i2c1, KEYPAD_ADDR, command, 4, false, 10000);
        if (result != 4){
          printf("Button %d failed: I2C result = %d\n", i, result);
        }
    }
    pt_add_thread(protothread_keypad);
    pt_add_thread(protothread_slide);
    pt_schedule_start;
    return 0;
}
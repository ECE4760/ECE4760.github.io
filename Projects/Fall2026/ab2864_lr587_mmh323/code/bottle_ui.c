/* BEGIN AI GENERATED CODE (2026-11-12 to 2026-12-08): this whole file was written with AI help (Claude).
 * Comments that start with /// were written by us (the team). Comments with // or slash-star were written by AI. */
/*
 * Smart Thermal Water Bottle - UI front end with a LIVE DS18B20 water-temperature sensor.
 * Pico 2 (RP2350) + ILI9340C 240x320 SPI TFT + rotary encoder + DS18B20 on 1-Wire.
 *
 * The TEC starts off. Turn for target, click for mode, or hold five seconds to edit PWM.
 * USB line commands are available for manual bench control.
 * Cooling uses INA high for the current wiring. Heating uses the opposite output polarity.
 *
 * Wiring (as built, Dec 8):
 *   H-bridge: GP0 INA, GP1 INB, GP2 PWM (10 kHz); GP4 status input (unused, TEC_USE_ENABLE_SENSE 0)
 *   Display : GP19 SCK, GP18 MOSI, GP22 CS, GP20 D/C, GP21 RESET, GP16 backlight (high = on);
 *             GP17 MISO is wired but unused (software SPI)
 *   Encoder : GP12 A, GP13 B, GP14 switch (internal pull-ups, switch to GND; GP3 driven low as a spare return)
 *   DS18B20 : GP26 = DQ with a 4.7 k resistor to 3.3 V; VDD = 3.3 V; GND = GND
 *   Fan     : wired straight to 12 V; GP6 PWM and GP7 tach are unused
 *
 * MODES (what the user picks):   OFF | AUTO | COOL | HEAT
 * STATES (what the bottle is doing): STANDBY | READY | COOLING | HEATING | FAULT
 *
 * INPUTS - the UI only knows four events, so any hardware can feed them:
 *   rotate up / rotate down : target temperature +/- 1 F          (41 .. 113 F)
 *   short press             : cycle AUTO -> COOL -> HEAT; in FAULT it acknowledges
 *   long press              : ON / OFF (OFF = standby)
 * Serial (USB) keys:
 *   C cooling, H heating, 0-100 duty, x stop, ? status. Send each command with Enter.
 *   w/s target up/down   m short press   o long press   f inject a fault (UI test)
 *   b cycle sensor resolution 9/10/11/12 bit   r re-detect the sensor
 */
/*
 * TABLE OF CONTENTS (line numbers)
 *      1 -   65  Header comment and #includes
 *     66 -   93  H-bridge and fan pins, fan PWM setup
 *     94 -  168  Peltier (TEC) driver: tec_init, tec_set_duty, tec_apply
 *    169 -  171  Temperature probe pin
 *    172 -  251  Screen driver: software SPI, tft_init
 *    252 -  332  Graphics: rectangles, text, font
 *    333 -  370  Modes, states and settings (variables)
 *    371 -  392  Knob and button events: ev_rotate, ev_press, ev_long
 *    393 -  437  Temperature probe reading: sensor_poll
 *    438 -  463  Thermostat: model_step (heat / cool / stop)
 *    464 -  592  Screen layout: ui_static, ui_draw
 *    593 -  733  Rotary encoder (knob) and push button
 *    734 -  788  Peltier control and safety: tec_can_run, tec_poll
 *    789 -  992  Pin-finder test commands: scan, scan2, sckscan, btn
 *    993 - 1156  USB serial commands: handle_serial_line
 *   1157 - 1209  main(): setup and the 5 ms loop
 */

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/gpio.h"
#include "hardware/clocks.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"

#include "font_glcd.c"      /* 5x7 font: static const unsigned char font[256*5] */
#include "ds18b20.h"
/// Motor Driver/H-Bridge pins
#define PIN_TEC_INA     0
#define PIN_TEC_INB     1
#define PIN_TEC_PWM     2
#define PIN_ENABLE_OK   4 
#define TEC_USE_ENABLE_SENSE 0  /* Set to 1 when ENA/ENB sense is wired to GP4. */
///^^Legacy code if we wanted to allow for current sensing to see how much current is being used 

#define PIN_FAN_PWM     6  /* Unused: the 2-wire fan is wired straight to 12 V (a fan buffer was planned but not built). */
#define PIN_FAN_TACH    7
#define FAN_PWM_HZ 25000 ///How fast the PWM signal is updated (so a duty cycle of 50%, will be checking 1/FAN_PWM_HZ second to update when to change the pulse)
///The higher the FAN_PWM_HZ, the 'smoother' the movement will feel, however for fan without resistance that already moves so fast this will not make a difference. 
///^ Legacy code, for use if fan is compatabile with PWM for speed control and want to measure the RPM of the fan 


//Sets up the PWM for the fan on GP6 at 25 kHz, duty cycle is at 100% so the fan just runs full speed the whole time
static void fan_init(void) {
    uint fan_slice = pwm_gpio_to_slice_num(PIN_FAN_PWM); /// Find out which PWM slice is connected to the fan pin (it's slice 3, channel A for GP6, as from the datasheet)
    uint fan_channel = pwm_gpio_to_channel(PIN_FAN_PWM);
    uint fan_period = clock_get_hz(clk_sys) / FAN_PWM_HZ;
    pwm_set_wrap(fan_slice, fan_period - 1); /// This section configures the period of the PWM signals pt 1
    pwm_set_clkdiv(fan_slice, 1.0f); /// This section configures the period of the PWM signals pt 2 & //clockdivide: Can't exceed 256 (8 bits)
    pwm_set_chan_level(fan_slice, fan_channel, fan_period); /// This sets duty cycle
    gpio_set_function(PIN_FAN_PWM, GPIO_FUNC_PWM); 
    pwm_set_enabled(fan_slice, true);
}


///Set the PWM Freq of the motor driver itself
#define TEC_PWM_HZ 10000
#define TEC_CHANGEOVER_MS 500 ///Time needed to not break the motor driver from switching directions too fast from 12v to -12v, and to protect the Peltier from flipping straight from hot to cold
typedef enum { TEC_OFF, TEC_A, TEC_B } TecDirection;
#define TEC_COOLING TEC_A ///Two different configurations (which pin is high or low on the motor driver)
#define TEC_HEATING TEC_B

static TecDirection tec_direction; ///static so only this file can see it, and it keeps its value between calls (it changes every time the Peltier switches direction)
static absolute_time_t tec_resume_at, tec_setting_since; 

//Gives back a mask with a 1 in the spot for each direction pin on the H-bridge (GP0 = INA, GP1 = INB)
//Used with gpio_put_masked() so both pins change at the same time and can never both be high (that would brake the motor driver)
static uint32_t tec_direction_mask(void) {
    return (1u << PIN_TEC_INA) | (1u << PIN_TEC_INB);
}

static uint tec_slice, tec_channel, tec_period, tec_duty;

//Sets the peltier power in percent (0-100) by changing the PWM level on GP2, and saves the time this setting started
static void tec_set_duty(uint duty) {
    pwm_set_chan_level(tec_slice, tec_channel, tec_period * duty / 100); ///Same as previous duty cycle code for fan, but used for motor driver
    tec_duty = duty;
    tec_setting_since = get_absolute_time();
}

//Sets up the motor driver when the Pico boots (both direction pins as outputs and low so it's off, then 10 kHz PWM on GP2 at 0%)
static void tec_init(void) {
    const uint32_t directions = tec_direction_mask();
    gpio_init_mask(directions);
    gpio_put_masked(directions, 0); ///Turn them all off (both direction pins low)
    gpio_set_dir_out_masked(directions); ///Make them outputs so we can drive them
    gpio_init(PIN_ENABLE_OK);  // Shared diagnostic line, input only.
    gpio_init(PIN_FAN_TACH);   // Tach wire shown in the diagram.
    ///Same as shown before for PWM, this time for the motor driver
    tec_slice = pwm_gpio_to_slice_num(PIN_TEC_PWM);
    tec_channel = pwm_gpio_to_channel(PIN_TEC_PWM);
    tec_period = clock_get_hz(clk_sys) / TEC_PWM_HZ;
    pwm_set_wrap(tec_slice, tec_period - 1);
    pwm_set_clkdiv(tec_slice, 1.0f);
    tec_set_duty(0);
    gpio_set_function(PIN_TEC_PWM, GPIO_FUNC_PWM);
    pwm_set_enabled(tec_slice, true);
}

static void tec_apply(TecDirection direction, uint duty) { ///function used to send the updated setting to the motor driver
    if (tec_direction != TEC_OFF && (direction != tec_direction || duty == 0)) { ///make sure it's not off (so if duty cycle is set high without a direction specified it does not randomly go cold or hot)
        tec_set_duty(0); 
        gpio_put_masked(tec_direction_mask(), 0);
        tec_direction = TEC_OFF;
        tec_resume_at = make_timeout_time_ms(TEC_CHANGEOVER_MS);
    }
    if (direction == TEC_OFF || duty == 0 || !time_reached(tec_resume_at)) return;

    if (direction != tec_direction) {
        uint pin = direction == TEC_A ? PIN_TEC_INA : PIN_TEC_INB;
        gpio_put_masked(tec_direction_mask(), 1u << pin);
        tec_direction = direction;
    }
    if (duty != tec_duty) tec_set_duty(duty);
}

//How many seconds the peltier has been on at this power (0 if it's off)
static uint32_t tec_elapsed_seconds(void) {
    if (!tec_duty) return 0;
    return (uint32_t)(absolute_time_diff_us(tec_setting_since, get_absolute_time()) / 1000000);
}

//Prints the peltier power, PWM counts and how long it's been at this setting to the serial monitor
static void tec_print_status(void) {
    printf("PWM command: %u%% (%u/%u counts at %d Hz), %lu s at this setting, ENABLE_OK GP%d: %s\r\n",
           tec_duty, tec_period * tec_duty / 100, tec_period, TEC_PWM_HZ,
           (unsigned long)tec_elapsed_seconds(), PIN_ENABLE_OK, !TEC_USE_ENABLE_SENSE ? "not monitored" :
           gpio_get(PIN_ENABLE_OK) ? "high" : "low");
}

#define PIN_DS 26                 /* DS18B20 DQ line, 4.7k pull-up to 3.3 V */
#define SENSOR_BITS_DEFAULT 9     /* 9-bit = fastest (94 ms, ~10 reads/s, 0.5 C steps). 12-bit = 750 ms, 0.0625 C. Key 'b' cycles. */

/* ======================= display pins and driver ======================= */
/* BEGIN AI GENERATED CODE (2026-12-08 04:00): pins changed to match the hand-traced braided wiring.
 * Original: MISO 16, CS 17, SCK 18, MOSI 19, DC 20, RST 21, LED 22 on hardware spi0.
 * Now: MOSI GP18, MISO GP17 (unused), CS GP22, DC GP20, RST GP21, SCK GP19 (new wire), backlight LED GP16.
 * MOSI on GP18 is not a hardware-SPI TX pin, so the display is driven by software (bit-banged) SPI.
 * SCK is GP19 (confirmed Dec 8). It stays a variable so "sck N" or "sckscan" can change it if the wiring moves. */
#define PIN_MOSI  18
#define PIN_CS    22
#define PIN_DC    20
#define PIN_RST   21
#define PIN_LED   16                /* backlight: high = on */
static uint tft_sck = 19;                 /* best guess until "sckscan" says otherwise */
#define TFT_W 240
#define TFT_H 320

static inline void cs_low(void)  { gpio_put(PIN_CS, 0); }
static inline void cs_high(void) { gpio_put(PIN_CS, 1); }
static inline void dc_cmd(void)  { gpio_put(PIN_DC, 0); }
static inline void dc_data(void) { gpio_put(PIN_DC, 1); }

/* SPI mode 0, MSB first, roughly 10 MHz. */
static void tft_write(const uint8_t *b, size_t n) {
    const uint32_t sck = 1u << tft_sck, mosi = 1u << PIN_MOSI;
    for (size_t i = 0; i < n; i++) {
        uint8_t v = b[i];
        for (int k = 0; k < 8; k++) {
            if (v & 0x80) sio_hw->gpio_set = mosi; else sio_hw->gpio_clr = mosi;
            busy_wait_at_least_cycles(4);
            sio_hw->gpio_set = sck;
            busy_wait_at_least_cycles(4);
            sio_hw->gpio_clr = sck;
            v <<= 1;
        }
    }
}

static void tft_cmd(uint8_t cmd) { dc_cmd(); cs_low(); tft_write(&cmd, 1); cs_high(); }
static void tft_data(const uint8_t *b, size_t n) { dc_data(); cs_low(); tft_write(b, n); cs_high(); }
/* END AI GENERATED CODE */
static void tft_cmd_data(uint8_t cmd, const uint8_t *b, size_t n) { tft_cmd(cmd); if (n) tft_data(b, n); }

//Resets the ILI9341 screen and sends all its startup settings (power, gamma, color format, rotation), then turns it on
//The startup register values are the same as the Adafruit ILI9341 library (MIT license)
static void tft_init(void) {
    /* BEGIN AI GENERATED CODE (2026-12-08 04:00): software SPI pin setup */
    const uint outs[] = {tft_sck, PIN_MOSI, PIN_CS, PIN_DC, PIN_RST};
    for (int i = 0; i < 5; i++) { gpio_init(outs[i]); gpio_set_dir(outs[i], GPIO_OUT); gpio_put(outs[i], 0); }
    gpio_put(PIN_CS, 1); gpio_put(PIN_DC, 1); gpio_put(PIN_RST, 1);
    gpio_init(PIN_LED); gpio_set_dir(PIN_LED, GPIO_OUT); gpio_put(PIN_LED, 1);   /* backlight on */
    /* END AI GENERATED CODE */

    gpio_put(PIN_RST, 1); sleep_ms(5);
    gpio_put(PIN_RST, 0); sleep_ms(20);
    gpio_put(PIN_RST, 1); sleep_ms(150);

    tft_cmd_data(0xEF, (uint8_t[]){0x03, 0x80, 0x02}, 3);
    tft_cmd_data(0xCF, (uint8_t[]){0x00, 0xC1, 0x30}, 3);
    tft_cmd_data(0xED, (uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4);
    tft_cmd_data(0xE8, (uint8_t[]){0x85, 0x00, 0x78}, 3);
    tft_cmd_data(0xCB, (uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5);
    tft_cmd_data(0xF7, (uint8_t[]){0x20}, 1);
    tft_cmd_data(0xEA, (uint8_t[]){0x00, 0x00}, 2);
    tft_cmd_data(0xC0, (uint8_t[]){0x23}, 1);
    tft_cmd_data(0xC1, (uint8_t[]){0x10}, 1);
    tft_cmd_data(0xC5, (uint8_t[]){0x3E, 0x28}, 2);
    tft_cmd_data(0xC7, (uint8_t[]){0x86}, 1);
    tft_cmd_data(0x36, (uint8_t[]){0x48}, 1);          /* portrait, BGR */
    tft_cmd_data(0x3A, (uint8_t[]){0x55}, 1);          /* RGB565 */
    tft_cmd_data(0xB1, (uint8_t[]){0x00, 0x18}, 2);
    tft_cmd_data(0xB6, (uint8_t[]){0x08, 0x82, 0x27}, 3);
    tft_cmd_data(0xF2, (uint8_t[]){0x00}, 1);
    tft_cmd_data(0x26, (uint8_t[]){0x01}, 1);
    tft_cmd_data(0xE0, (uint8_t[]){0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1,
                                   0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00}, 15);
    tft_cmd_data(0xE1, (uint8_t[]){0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1,
                                   0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F}, 15);
    tft_cmd(0x11); sleep_ms(120);
    tft_cmd(0x29); sleep_ms(20);
}

/* ==== tiny graphics layer. Font table (font_glcd.c) copied from the ECE 4760 course VGA library by Bruce Land; originally Adafruit GFX ==== */
#define RGB(r,g,b) ((uint16_t)((((r)&0xF8)<<8)|(((g)&0xFC)<<3)|((b)>>3)))
#define C_BG    RGB(8,10,16)
#define C_PANEL RGB(30,34,48)
#define C_TEXT  RGB(255,255,255)
#define C_DIM   RGB(140,148,165)
#define C_COOL  RGB(40,140,255)
#define C_HEAT  RGB(255,120,30)
#define C_OK    RGB(40,200,90)
#define C_OFF   RGB(90,96,110)
#define C_FAULT RGB(230,30,40)
#define C_WARN  RGB(255,200,40)
#define C_BLACK RGB(0,0,0)

//Tells the screen which box the next pixels go in (columns with 0x2A, rows with 0x2B), then starts writing pixels (0x2C)
static void tft_set_window(int x0, int y0, int x1, int y1) {
    tft_cmd_data(0x2A, (uint8_t[]){x0 >> 8, x0 & 0xFF, x1 >> 8, x1 & 0xFF}, 4);
    tft_cmd_data(0x2B, (uint8_t[]){y0 >> 8, y0 & 0xFF, y1 >> 8, y1 & 0xFF}, 4);
    tft_cmd(0x2C);
}

//Fills a rectangle with one color (cuts it off at the screen edges first). Every shape and text box on the screen uses this
static void fill_rect(int x, int y, int w, int h, uint16_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > TFT_W) w = TFT_W - x;
    if (y + h > TFT_H) h = TFT_H - y;
    if (w <= 0 || h <= 0) return;
    tft_set_window(x, y, x + w - 1, y + h - 1);
    static uint8_t line[TFT_W * 2];
    for (int i = 0; i < w; i++) { line[2*i] = c >> 8; line[2*i+1] = c & 0xFF; }
    dc_data(); cs_low();
    for (int r = 0; r < h; r++) tft_write(line, w * 2);
    cs_high();
}

/* one character, integer scale 1..6, drawn with its own background (no flicker) */
static void draw_char(int x, int y, char ch, int s, uint16_t fg, uint16_t bg) {
    static uint8_t buf[36 * 48 * 2];
    int w = 6 * s, h = 8 * s;
    if (x < 0 || y < 0 || x + w > TFT_W || y + h > TFT_H) return;
    const unsigned char *g = &font[(unsigned char)ch * 5];
    int n = 0;
    for (int py = 0; py < h; py++) {
        int row = py / s;
        for (int px = 0; px < w; px++) {
            int col = px / s;
            bool on = (col < 5) && ((g[col] >> row) & 1);
            uint16_t c = on ? fg : bg;
            buf[n++] = c >> 8; buf[n++] = c & 0xFF;
        }
    }
    tft_set_window(x, y, x + w - 1, y + h - 1);
    tft_data(buf, n);
}

//Draws text one letter at a time (each letter is 6 pixels wide times the scale), gives back the x where it ended
static int draw_text(int x, int y, const char *s, int sc, uint16_t fg, uint16_t bg) {
    for (; *s; s++, x += 6 * sc) draw_char(x, y, *s, sc, fg, bg);
    return x;
}
static int text_w(const char *s, int sc) { return (int)strlen(s) * 6 * sc; }

/* small degree ring */
static void draw_degree(int x, int y, int size, int t, uint16_t fg, uint16_t bg) {
    fill_rect(x, y, size, size, bg);
    fill_rect(x + t, y, size - 2*t, t, fg);
    fill_rect(x + t, y + size - t, size - 2*t, t, fg);
    fill_rect(x, y + t, t, size - 2*t, fg);
    fill_rect(x + size - t, y + t, t, size - 2*t, fg);
}

/* text that only redraws when its content or colours change */
typedef struct { char s[24]; uint16_t fg, bg; } TextCache;
//Same as draw_text, but doesn't redraw if the text and colors didn't change from last time (so the screen doesn't flicker)
static void put_text(TextCache *c, int x, int y, const char *s, int sc, uint16_t fg, uint16_t bg) {
    if (!strcmp(c->s, s) && c->fg == fg && c->bg == bg) return;
    draw_text(x, y, s, sc, fg, bg);
    strncpy(c->s, s, sizeof c->s - 1); c->s[sizeof c->s - 1] = 0; c->fg = fg; c->bg = bg;
}

/* ======================= bottle model + real sensor ======================= */
typedef enum { M_OFF, M_AUTO, M_COOL, M_HEAT } UiMode;
typedef enum { S_OFF, S_READY, S_COOLING, S_HEATING, S_FAULT } UiState;
typedef enum { F_NONE, F_HOT, F_SENSOR, F_FAN } Fault;
static const char *MODE_NAME[]  = {"OFF", "AUTO", "COOL", "HEAT"};
static const char *STATE_NAME[] = {"STANDBY", "READY", "COOLING", "HEATING", "FAULT"};
static const char *FAULT_NAME[] = {"", "HOT SIDE", "SENSOR", "FAN"};

#define TARGET_MIN  5.0f
#define TARGET_MAX  45.0f      /* conservative heating limit (scald protection) */
#define TARGET_STEP (5.0f / 9.0f)   /* one click = 1 degree F, expressed in C */
#define HYST_C      0.5f       /* +/- band around the target counted as READY */

static UiMode  mode = M_OFF, last_mode = M_AUTO;
#define TEC_DUTY_STEP 5
#define TEC_ENCODER_MAX_DUTY 20
static uint encoder_duty_setting = TEC_DUTY_STEP, encoder_duty;
static bool encoder_edit_pwm;
static bool serial_override;
/* BEGIN AI GENERATED CODE (2026-12-08 05:00): presentation settings */
static bool debug_mode = false;      /* "debug" toggles: raw sensor line, every encoder click, every button edge */
static uint serial_power = 20;       /* % power used by the H / C commands; type a number to change it */
/* END AI GENERATED CODE */
static uint requested_duty;
static TecDirection requested_direction;
static UiState state = S_OFF;
static Fault   fault = F_NONE, fault_inject = F_NONE;
static float   target_c = 16.0f;            /* all control maths is in Celsius */
static float   water_c = 0.0f;              /* REAL temperature from the DS18B20 */

/* ---- DS18B20 sensor state ---- */
static bool     sensor_ok = false;
static int      sensor_bits = SENSOR_BITS_DEFAULT;
static volatile bool sn_reconfig = false;
static int16_t  sn_raw = 0;
static uint32_t sn_reads = 0, sn_errors = 0, sn_last_ok_ms = 0;
static float    sn_hz = 0.0f;

//When the knob is turned (or w/s typed), moves the target temp up or down one step and keeps it between the min and max
static void ev_rotate(int dir) {
    if (fault) return;
    target_c += dir * TARGET_STEP;
    if (target_c < TARGET_MIN) target_c = TARGET_MIN;
    if (target_c > TARGET_MAX) target_c = TARGET_MAX;
}
//Clears the fault once the user acknowledges it
static void fault_ack(void) { fault = F_NONE; fault_inject = F_NONE; }
//Short press (or m typed) clears a fault if there is one, if not it goes to the next mode (AUTO -> COOL -> HEAT -> AUTO)
static void ev_press(void) {
    if (fault) { fault_ack(); return; }
    if (mode == M_OFF) return;
    mode = (mode == M_AUTO) ? M_COOL : (mode == M_COOL) ? M_HEAT : M_AUTO;
    last_mode = mode;
}
//Long press (or o typed) turns everything off, or back on in whatever mode it was in before
static void ev_long(void) {
    if (mode == M_OFF) mode = last_mode;
    else { last_mode = mode; mode = M_OFF; }
}

/* ---- read the DS18B20 as fast as it converts: start, poll for done, read, start again ---- */
static void sensor_poll(void) {
    static enum { SN_INIT, SN_START, SN_WAIT } st = SN_INIT;
    static uint32_t t_retry = 0;
    static bool first = true;
    uint32_t now = to_ms_since_boot(get_absolute_time());

    if (sn_reconfig) { sn_reconfig = false; st = SN_INIT; t_retry = 0; }

    switch (st) {
    case SN_INIT:
        if (now < t_retry) break;
        if (ds18b20_init(PIN_DS) && ds18b20_set_resolution(sensor_bits)) {
            const uint8_t *r = ds18b20_rom();
            printf("DS18B20 found, ROM %02X%02X%02X%02X%02X%02X%02X%02X, %d-bit, %s power\r\n",
                   r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], sensor_bits,
                   ds18b20_parasite() ? "parasite" : "external");
            first = true;
            st = SN_START;
        } else {
            t_retry = now + 1000;           /* no sensor: try again in a second */
        }
        break;
    case SN_START:
        if (ds18b20_start()) st = SN_WAIT;
        else { sn_errors++; st = SN_INIT; t_retry = now + 500; }
        break;
    case SN_WAIT:
        if (!ds18b20_done()) break;
        int16_t raw;
        if (ds18b20_read_raw(&raw) && raw > -880 && raw < 2000) {
            sn_raw = raw;
            water_c = ds18b20_raw_to_c(raw);        /* raw / 16 = degrees C */
            sn_reads++;
            sn_last_ok_ms = now;
        } else {
            sn_errors++;                            /* bad CRC, or the 85 C power-on value */
        }
        first = false;
        st = SN_START;                              /* go again immediately */
        break;
    }
    sensor_ok = (sn_reads > 0) && (now - sn_last_ok_ms < 2000);
}

//This is the thermostat, it runs 10 times a second. If there's any fault it goes straight to FAULT. If not, it compares the water temp
//to the target and picks COOLING, HEATING or READY. HYST_C is a small window around the target so it doesn't keep flipping back and forth
//when it's close, and once it starts heating or cooling it keeps going until the water actually hits the target
static void model_step(float dt) {
    (void)dt;
    /* safety first: faults latch and force everything off */
    bool sensor_bad = (to_ms_since_boot(get_absolute_time()) > 3000 && !sensor_ok) || fault_inject == F_SENSOR;
    if (sensor_bad && fault == F_NONE) fault = F_SENSOR;
    if (!sensor_bad && fault == F_SENSOR) fault = F_NONE;          /* a sensor fault clears itself when readings return */
    if (fault_inject != F_NONE && fault == F_NONE) fault = fault_inject;

    if (fault != F_NONE) { state = S_FAULT; }
    else if (mode == M_OFF) { state = S_OFF; }
    else {
        float err = water_c - target_c;                 /* + means too warm */
        bool can_cool = (mode == M_AUTO || mode == M_COOL);
        bool can_heat = (mode == M_AUTO || mode == M_HEAT);
        if (state == S_COOLING && err > 0 && can_cool) { /* keep going until the target */ }
        else if (state == S_HEATING && err < 0 && can_heat) { }
        else if (err >  HYST_C && can_cool) state = S_COOLING;
        else if (err < -HYST_C && can_heat) state = S_HEATING;
        else state = S_READY;
    }

}

/* ======================= screen ======================= */
static uint16_t state_color(UiState s) {
    switch (s) {
        case S_COOLING: return C_COOL;
        case S_HEATING: return C_HEAT;
        case S_READY:   return C_OK;
        case S_FAULT:   return C_FAULT;
        default:        return C_OFF;
    }
}

#define BAR_X 16
#define BAR_W 208
#define PBAR_X 60
#define PBAR_W 120

//Draws the parts of the screen that never change (background, title, labels and the bar scale), only called once at startup
static void ui_static(void) {
    fill_rect(0, 0, TFT_W, TFT_H, C_BG);
    fill_rect(0, 0, TFT_W, 28, C_PANEL);
    draw_text(8, 6, "THERMAL BOTTLE", 2, C_TEXT, C_PANEL);
    draw_text(196, 6, "LIVE", 2, C_OK, C_PANEL);

    draw_text(16, 80, "WATER", 2, C_DIM, C_BG);
    draw_degree(170, 104, 10, 2, C_TEXT, C_BG);          /* big value is in Fahrenheit */
    draw_char(184, 108, 'F', 4, C_TEXT, C_BG);

    draw_text(BAR_X, 178, "32F", 1, C_DIM, C_BG);        /* bar spans 0..50 C = 32..122 F */
    draw_text(BAR_X + BAR_W / 2 - 9, 178, "77F", 1, C_DIM, C_BG);
    draw_text(BAR_X + BAR_W - 18, 178, "122F", 1, C_DIM, C_BG);

    draw_text(16, 196, "TARGET", 2, C_DIM, C_BG);
    draw_degree(214, 196, 6, 2, C_TEXT, C_BG);
    draw_char(222, 196, 'F', 2, C_TEXT, C_BG);

    draw_text(16, 264, "PWM", 2, C_DIM, C_BG);
}

//Redraws the parts of the screen that do change (water and target temp, state, mode, bars, power)
//It remembers what it drew last time and only redraws something if its value changed
static void ui_draw(void) {
    static TextCache c_water, c_watc, c_target, c_targc, c_pct, c_info, c_controls;
    static int  d_state = -1, d_mode = -1, d_wpx = -1, d_tpx = -1, d_ppx = -1;
    static uint16_t d_bar_col = 0, d_pbar_col = 0;
    char b[40];
    UiState shown = S_OFF;
    if (fault) shown = S_FAULT;
    else if (tec_direction == TEC_COOLING) shown = S_COOLING;
    else if (tec_direction == TEC_HEATING) shown = S_HEATING;
    uint16_t sc = state_color(shown);

    /* state badge */
    if ((int)shown != d_state) {
        d_state = shown;
        fill_rect(8, 32, 224, 40, sc);
        int w = text_w(STATE_NAME[shown], 3);
        draw_text(8 + (224 - w) / 2, 40, STATE_NAME[shown], 3,
                  shown == S_FAULT ? C_TEXT : C_BLACK, sc);
    }

    /* big water temperature in Fahrenheit (F = C * 9/5 + 32), Celsius shown small beside the label */
    bool have = sensor_ok && fault != F_SENSOR;
    if (have) snprintf(b, sizeof b, "%5.1f", c_to_f(water_c));
    else      snprintf(b, sizeof b, " --.-");
    put_text(&c_water, 16, 98, b, 5, C_TEXT, C_BG);
    if (have) snprintf(b, sizeof b, "%6.2fC", water_c);
    else      snprintf(b, sizeof b, "  --.-C");
    put_text(&c_watc, 100, 80, b, 2, C_DIM, C_BG);

    /* thermometer bar with target marker */
    int wpx = (int)(fminf(fmaxf(water_c, 0.0f), 50.0f) / 50.0f * BAR_W);
    int tpx = (int)(target_c / 50.0f * BAR_W);
    if (wpx != d_wpx || tpx != d_tpx || sc != d_bar_col) {
        d_wpx = wpx; d_tpx = tpx; d_bar_col = sc;
        fill_rect(BAR_X, 150, BAR_W, 26, C_BG);
        fill_rect(BAR_X, 156, BAR_W, 14, C_PANEL);
        fill_rect(BAR_X, 156, wpx, 14, sc == C_OFF ? C_DIM : sc);
        fill_rect(BAR_X + tpx - 2, 150, 4, 26, C_TEXT);
    }

    /* target value: Fahrenheit big, Celsius small underneath */
    snprintf(b, sizeof b, "%5.1f", c_to_f(target_c));
    put_text(&c_target, 92, 192, b, 4, C_TEXT, C_BG);
    snprintf(b, sizeof b, "%5.1fC", target_c);
    put_text(&c_targc, 16, 214, b, 2, C_DIM, C_BG);

    /* mode chips */
    if ((int)mode != d_mode) {
        d_mode = mode;
        for (int i = 0; i < 4; i++) {
            int x = 16 + i * 54;
            bool sel = (i == (int)mode);
            uint16_t bg = sel ? C_TEXT : C_PANEL, fg = sel ? C_BLACK : C_DIM;
            fill_rect(x, 232, 50, 24, bg);
            draw_text(x + (50 - text_w(MODE_NAME[i], 2)) / 2, 236, MODE_NAME[i], 2, fg, bg);
        }
    }

    /* power bar and percent */
    int ppx = tec_duty * PBAR_W / 100;
    if (ppx != d_ppx || sc != d_pbar_col) {
        d_ppx = ppx; d_pbar_col = sc;
        fill_rect(PBAR_X, 264, PBAR_W, 16, C_PANEL);
        fill_rect(PBAR_X, 264, ppx, 16, sc == C_OFF ? C_DIM : sc);
    }
    snprintf(b, sizeof b, "%3u%%", tec_duty);
    put_text(&c_pct, 188, 264, b, 2, C_TEXT, C_BG);
    if (encoder_edit_pwm)
        snprintf(b, sizeof b, "CLICK: PWM %3u%%        ", encoder_duty_setting);
    else
        snprintf(b, sizeof b, "TURN: TEMP  CLICK: MODE");
    put_text(&c_controls, 16, 306, b, 1, C_TEXT, C_BG);
    static TextCache c_run;
    snprintf(b, sizeof b, "%7lus", (unsigned long)tec_elapsed_seconds());
    put_text(&c_run, 174, 306, b, 1, C_TEXT, C_BG);

    /* sensor status line (bits, reads per second), or the fault reason */
    if (fault) {
        snprintf(b, sizeof b, "FAULT:%-11s", FAULT_NAME[fault]);
        put_text(&c_info, 16, 286, b, 2, C_FAULT, C_BG);
    } else if (!sensor_ok) {
        snprintf(b, sizeof b, "%-17s", "SENSOR STARTING");
        put_text(&c_info, 16, 286, b, 2, C_DIM, C_BG);
    } else {
        snprintf(b, sizeof b, "SENS OK %db %.1fHz  ", sensor_bits, sn_hz);
        put_text(&c_info, 16, 286, b, 2, C_TEXT, C_BG);
    }
}

/* ======================= rotary encoder + push switch ======================= */
#define PIN_ENC_A   12
#define PIN_ENC_B   13
#define PIN_ENC_SW  14          /* Internal pull-up, switch closes to GND (GP3 is also driven low as a spare return). */
#define PIN_ENC_RETURN 3
/* BEGIN AI GENERATED CODE (2026-12-08 05:00): button input pins. GP14 is the planned one; the others are every
 * spare GPIO not used by the display, Peltier driver, fan, sensor or encoder. Any of them going low = pressed. */
static const uint BTN_PINS[] = {14, 15, 5, 8, 9, 10, 11, 27, 28};
#define BTN_N ((int)(sizeof BTN_PINS / sizeof BTN_PINS[0]))
static int btn_last_pin = -1;
//Returns true if the button is pressed on any of the pins it could be on (pressed = pin pulled low), and remembers which pin it was
static bool btn_read(void) {
    for (int i = 0; i < BTN_N; i++) if (!gpio_get(BTN_PINS[i])) { btn_last_pin = (int)BTN_PINS[i]; return true; }
    return false;
}
/* END AI GENERATED CODE */
#define ENC_DIR     (+1)        /* set to -1 if clockwise lowers the target */
#define ENC_QUARTERS_PER_DETENT 4   /* use 2 if one click moves the target twice */
#define STANDBY_HOLD_US 800000
#define PWM_EDIT_HOLD_US 5000000

static volatile int enc_acc = 0;
static uint8_t enc_prev;

/* quadrature decode: every A or B edge is one quarter step; bad transitions count 0 */
static void enc_irq(uint gpio, uint32_t events) {
    static const int8_t T[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
    uint8_t now = (gpio_get(PIN_ENC_A) << 1) | gpio_get(PIN_ENC_B);
    static int quarters = 0;
    quarters += T[(enc_prev << 2) | now];
    enc_prev = now;
    /* The PEC11 rests with A and B both high. Count one detent each time it
     * returns there, as long as most of the cycle went one way. This tolerates
     * missed or bouncy edges instead of losing the click. */
    if (now == 3) {
        if (quarters >= 2) enc_acc++;
        else if (quarters <= -2) enc_acc--;
        quarters = 0;
    }
}

//Sets up the encoder and button pins as inputs with pull-ups, and turns on the interrupt that counts the knob clicks
static void input_init(void) {
    gpio_init(PIN_ENC_RETURN);
    gpio_put(PIN_ENC_RETURN, 0);
    gpio_set_dir(PIN_ENC_RETURN, GPIO_OUT);
    const uint pins[] = {PIN_ENC_A, PIN_ENC_B};
    for (int i = 0; i < 2; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_IN); gpio_pull_up(pins[i]); }
    /* BEGIN AI GENERATED CODE (2026-12-08 05:00): the push button may sit on any of these spare pins (to GND or GP3) */
    for (int i = 0; i < BTN_N; i++) { gpio_init(BTN_PINS[i]); gpio_set_dir(BTN_PINS[i], GPIO_IN); gpio_pull_up(BTN_PINS[i]); }
    /* END AI GENERATED CODE */
    enc_prev = (gpio_get(PIN_ENC_A) << 1) | gpio_get(PIN_ENC_B);
    gpio_set_irq_enabled_with_callback(PIN_ENC_A, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true, enc_irq);
    gpio_set_irq_enabled(PIN_ENC_B, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true);
}

//Switches to a new mode from the knob/button, takes control back from the serial monitor, and updates the thermostat right away
static void encoder_select_mode(UiMode selected) {
    serial_override = false;
    requested_duty = 0;
    requested_direction = TEC_OFF;
    mode = selected;
    encoder_duty = mode == M_OFF ? 0 : encoder_duty_setting;
    if (mode != M_OFF) last_mode = mode;
    model_step(0.0f);
    printf("Mode -> %s\r\n", MODE_NAME[mode]);
}

//Button press clears a fault (and goes to OFF), if not it goes to the next mode (OFF -> COOL -> HEAT -> OFF)
static void encoder_next_mode(void) {
    /* BEGIN AI GENERATED CODE (2026-12-08 04:45): short press cycles OFF(standby) -> COOL -> HEAT -> OFF; AUTO is skipped.
     * Was {M_COOL, M_OFF, M_HEAT, M_AUTO} (OFF -> COOL -> HEAT -> AUTO -> OFF). Index = current mode {OFF, AUTO, COOL, HEAT}. */
    static const UiMode next[] = {M_COOL, M_OFF, M_HEAT, M_OFF};
    /* END AI GENERATED CODE */
    if (fault || fault_inject) {
        fault_ack();
        encoder_select_mode(M_OFF);
    } else {
        encoder_select_mode(next[mode]);
    }
}

/* call every 20 ms */
static void input_poll(void) {
    uint32_t s = save_and_disable_interrupts();
    int n = enc_acc;
    enc_acc = 0;
    restore_interrupts(s);
    if (n) ev_rotate(n * ENC_DIR);
    /* BEGIN AI GENERATED CODE (2026-12-08 03:05): print encoder activity for testing without the display */
    if (n && debug_mode) {
        static long enc_total = 0;
        enc_total += n * ENC_DIR;
        printf("ENC turn %s %d click(s) | total %ld | target %.1f F\r\n",
               n * ENC_DIR > 0 ? "CW " : "CCW", abs(n), enc_total, target_c * 9.0f / 5.0f + 32.0f);
    }
    /* END AI GENERATED CODE */

    static bool down, edit_toggled, switch_ready;
    static int diff;
    static absolute_time_t pressed_at;
    bool raw = btn_read();   /* AI EDIT (2026-12-08 05:00): was !gpio_get(PIN_ENC_SW) */
    if (!raw) switch_ready = true;
    if (!switch_ready) return;  // Ignore a switch already held at boot.

    absolute_time_t now = get_absolute_time();
    if (raw == down) {
        diff = 0;
    } else if (++diff >= 2) {
        diff = 0;
        down = raw;
        /* BEGIN AI GENERATED CODE (2026-12-08 03:05): print button press/release */
        if (debug_mode) printf("ENC button %s (GP%d)\r\n", down ? "PRESSED" : "released", btn_last_pin);
        /* END AI GENERATED CODE */
        if (down) {
            pressed_at = now;
            edit_toggled = false;
        } else if (!edit_toggled) {
            if (absolute_time_diff_us(pressed_at, now) >= STANDBY_HOLD_US) {
                encoder_edit_pwm = false;
                encoder_select_mode(mode == M_OFF ? last_mode : M_OFF);
            } else if (encoder_edit_pwm) {
                encoder_duty_setting = encoder_duty_setting == TEC_ENCODER_MAX_DUTY
                    ? 0 : encoder_duty_setting + TEC_DUTY_STEP;
                encoder_select_mode(mode);
                printf("Encoder PWM setting: %u%%\r\n", encoder_duty_setting);
            } else {
                encoder_next_mode();
            }
        }
    }

    if (down && raw && !edit_toggled &&
        absolute_time_diff_us(pressed_at, now) >= PWM_EDIT_HOLD_US) {
        edit_toggled = true;
        encoder_edit_pwm = !encoder_edit_pwm;
        printf("Encoder PWM edit: %s (setting %u%%)\r\n",
               encoder_edit_pwm ? "on" : "off", encoder_duty_setting);
    }
}

/* ======================= TEC control and USB commands ======================= */

//Turns the peltier direction into a word so we can print it in the serial monitor
static const char *tec_direction_name(TecDirection direction) {
    return direction == TEC_COOLING ? "cooling" :
           direction == TEC_HEATING ? "heating" : "off";
}

//Safety check, the peltier can only run if the sensor is working, the water is below the max temp and there's no fault
static bool tec_can_run(void) {
    return (!TEC_USE_ENABLE_SENSE || gpio_get(PIN_ENABLE_OK)) && sensor_ok && !sn_reconfig &&
           water_c < TARGET_MAX && !fault && !fault_inject;
}

//Turns the peltier off and clears whatever power was asked for (from both the knob and the serial monitor)
static void tec_stop(void) {
    requested_duty = encoder_duty = 0;
    requested_direction = TEC_OFF;
    tec_apply(TEC_OFF, 0);
}

//Runs every loop. Picks the power (from the serial monitor if it took over, if not from the knob) and the direction
//(from the thermostat), stops everything if the safety check fails, then sends it to the motor driver with tec_apply
static void tec_poll(void) {
    uint duty = serial_override ? requested_duty : encoder_duty;
    if (duty && !tec_can_run()) {
        tec_stop();
        puts("TEC stopped: check probe, temperature, faults, and enable sense if configured.");
        duty = 0;
    }
    TecDirection direction = requested_direction;
    if (!serial_override) {
        direction = TEC_OFF;
        if (mode != M_OFF && state == S_COOLING) direction = TEC_COOLING;
        if (mode != M_OFF && state == S_HEATING) direction = TEC_HEATING;
    }
    tec_apply(direction, duty);
}

//One letter shortcuts from the serial monitor that act like the knob and button (w/s target, m mode, o on/off),
//plus f to test a fault and b/r for the temp sensor
static void handle_ui_key(int ch) {
    switch (ch) {
        case 'w': case '+': case 'k': ev_rotate(+1); break;
        case 's': case '-': case 'j': ev_rotate(-1); break;
        case 'm': ev_press(); break;
        case 'o': ev_long(); break;
        case 'f': fault_inject = (Fault)(fault_inject % 3 + 1); break;
        case 'b': sensor_bits = sensor_bits >= 12 ? 9 : sensor_bits + 1; sn_reconfig = true;
                  printf("[sensor resolution -> %d-bit]\r\n", sensor_bits); break;
        case 'r': sn_reconfig = true; printf("[re-detecting sensor]\r\n"); break;
        default: break;
    }
}

/* BEGIN AI GENERATED CODE (2026-12-08 03:20): display pin finder (serial commands "scan", "pull", "lite", "lite N")
 * For when the TFT wires are braided and nobody knows which wire is which. Restart the Pico after using these. */
static const uint PF_SCAN[] = {16, 17, 18, 19, 20, 21, 22};               /* pins the TFT is supposed to be on */
static const uint PF_ALL[]  = {5, 8, 9, 10, 11, 15, 16, 17, 18, 19, 20, 21, 22, 27, 28}; /* every free GPIO */
#define PF_NSCAN (sizeof PF_SCAN / sizeof PF_SCAN[0])
#define PF_NALL  (sizeof PF_ALL / sizeof PF_ALL[0])

static void pf_release(const uint *pins, int n) {
    for (int i = 0; i < n; i++) { gpio_init(pins[i]); gpio_set_dir(pins[i], GPIO_IN); gpio_pull_up(pins[i]); }
}

/* "pull": a pin wired to something with its own pull resistor (backlight, reset) won't follow the Pico's weak pulls. */
static void pf_pull_test(void) {
    printf("PULL TEST: pin  pulled-down  pulled-up\r\n");
    for (int i = 0; i < (int)PF_NALL; i++) {
        uint p = PF_ALL[i];
        gpio_init(p); gpio_set_dir(p, GPIO_OUT); gpio_put(p, 0); sleep_ms(1);  /* discharge first: RP2350 erratum E9 latches pulled-down pins high */
        gpio_disable_pulls(p); gpio_pull_down(p); gpio_set_dir(p, GPIO_IN); sleep_ms(2); int lo = gpio_get(p);
        gpio_pull_up(p);   sleep_ms(2); int hi = gpio_get(p);
        printf("  GP%-2u        %d            %d   %s\r\n", p, lo, hi,
               (lo == 0 && hi == 1) ? "" : "<-- wired to something with its own pull/drive");
    }
    pf_release(PF_ALL, PF_NALL);
    printf("PULL TEST done.\r\n");
}

/* "lite": raise one pin at a time; watch the screen and note which GP number makes it glow. */
static void pf_lite(int only) {
    pf_release(PF_ALL, PF_NALL);
    for (int i = 0; i < (int)PF_NALL; i++) { gpio_set_dir(PF_ALL[i], GPIO_OUT); gpio_put(PF_ALL[i], 0); }
    if (only >= 0) {
        gpio_init(only); gpio_set_dir(only, GPIO_OUT); gpio_put(only, 1);
        printf("LITE: only GP%d is HIGH now. Send 'lite' or restart to stop.\r\n", only);
        return;
    }
    for (int i = 0; i < (int)PF_NALL; i++) {
        uint p = PF_ALL[i];
        printf("LITE: GP%-2u HIGH  (%d of %d) - glowing now?\r\n", p, i + 1, (int)PF_NALL);
        gpio_put(p, 1); sleep_ms(4000); gpio_put(p, 0); sleep_ms(500);
    }
    printf("LITE: all pins at once for 4 s\r\n");
    for (int i = 0; i < (int)PF_NALL; i++) gpio_put(PF_ALL[i], 1);
    sleep_ms(4000);
    pf_release(PF_ALL, PF_NALL);
    printf("LITE done.\r\n");
}

/* Bit-banged SPI mode 0 transfer of one bit. */
static inline int pf_bit(uint sck, uint mosi, uint miso, int out) {
    gpio_put(mosi, out); busy_wait_us_32(1);
    gpio_put(sck, 1);    busy_wait_us_32(1);
    int in = gpio_get(miso);
    gpio_put(sck, 0);
    return in;
}

/* "scan": try every way of assigning SCK/MOSI/MISO/CS/DC/RST to GP16-22 and read the ILI9340 ID (cmd 0xD3 -> 0x9340/0x9341).
 * Works without the backlight, but needs the display powered and MISO (SDO) wired. */
static void pf_scan(void) {
    const char *role[6] = {"SCK", "MOSI", "MISO", "CS", "DC", "RST"};
    int idx[6], found = 0;
    uint32_t tries = 0;
    printf("SCAN: trying all 5040 wirings of GP16-22, about 40 s...\r\n");
    for (idx[0] = 0; idx[0] < 7; idx[0]++)
    for (idx[1] = 0; idx[1] < 7; idx[1]++) { if (idx[1]==idx[0]) continue;
    for (idx[2] = 0; idx[2] < 7; idx[2]++) { if (idx[2]==idx[0]||idx[2]==idx[1]) continue;
    for (idx[3] = 0; idx[3] < 7; idx[3]++) { if (idx[3]==idx[0]||idx[3]==idx[1]||idx[3]==idx[2]) continue;
    for (idx[4] = 0; idx[4] < 7; idx[4]++) { if (idx[4]==idx[0]||idx[4]==idx[1]||idx[4]==idx[2]||idx[4]==idx[3]) continue;
    for (idx[5] = 0; idx[5] < 7; idx[5]++) { if (idx[5]==idx[0]||idx[5]==idx[1]||idx[5]==idx[2]||idx[5]==idx[3]||idx[5]==idx[4]) continue;
        uint sck = PF_SCAN[idx[0]], mosi = PF_SCAN[idx[1]], miso = PF_SCAN[idx[2]];
        uint cs = PF_SCAN[idx[3]], dc = PF_SCAN[idx[4]], rst = PF_SCAN[idx[5]];
        pf_release(PF_SCAN, PF_NSCAN);
        uint outs[5] = {sck, mosi, cs, dc, rst};
        for (int k = 0; k < 5; k++) gpio_set_dir(outs[k], GPIO_OUT);
        gpio_put(sck, 0); gpio_put(mosi, 0); gpio_put(cs, 1); gpio_put(dc, 1);
        gpio_put(rst, 0); sleep_us(200); gpio_put(rst, 1); sleep_ms(6);
        gpio_put(cs, 0); gpio_put(dc, 0);
        for (int b = 7; b >= 0; b--) pf_bit(sck, mosi, miso, (0xD3 >> b) & 1);
        gpio_put(dc, 1);
        uint64_t v = 0;
        for (int b = 0; b < 40; b++) v = (v << 1) | (uint64_t)pf_bit(sck, mosi, miso, 0);
        gpio_put(cs, 1);
        bool hit = false;
        for (int s = 0; s <= 24; s++) { uint32_t w = (uint32_t)(v >> s) & 0xFFFF; if (w == 0x9340 || w == 0x9341) hit = true; }
        if (hit) {
            found++;
            printf("FOUND: SCK=GP%u MOSI=GP%u MISO=GP%u CS=GP%u DC=GP%u RST=GP%u  (read 0x%010llx)\r\n",
                   sck, mosi, miso, cs, dc, rst, (unsigned long long)v);
        }
        if (++tries % 1000 == 0) printf("SCAN: %lu / 5040\r\n", (unsigned long)tries);
    }}}}}
    pf_release(PF_SCAN, PF_NSCAN);
    (void)role;
    if (found) printf("SCAN done: %d match(es). The unused 7th pin is the backlight (LED/LITE).\r\n", found);
    else printf("SCAN done: NO display answered. Either it has no power (VCC/GND), MISO/SDO isn't wired, or it's on other pins.\r\n");
}

/* BEGIN AI GENERATED CODE (2026-12-08 03:45): "scan2" - wires traced by hand: MOSI=GP18, MISO=GP17, DC=GP20, RST=GP21.
 * Search only SCK and CS over every free pin (CS may also be tied low = none). Also tries MOSI/MISO swapped. */
static bool pf_try(uint sck, uint mosi, uint miso, int cs, uint dc, uint rst, uint64_t *out) {
    pf_release(PF_ALL, PF_NALL);
    gpio_set_dir(sck, GPIO_OUT); gpio_set_dir(mosi, GPIO_OUT); gpio_set_dir(dc, GPIO_OUT); gpio_set_dir(rst, GPIO_OUT);
    if (cs >= 0) { gpio_set_dir(cs, GPIO_OUT); gpio_put(cs, 1); }
    gpio_put(sck, 0); gpio_put(mosi, 0); gpio_put(dc, 1);
    gpio_put(rst, 0); sleep_us(200); gpio_put(rst, 1); sleep_ms(6);
    if (cs >= 0) gpio_put(cs, 0);
    gpio_put(dc, 0);
    for (int b = 7; b >= 0; b--) pf_bit(sck, mosi, miso, (0xD3 >> b) & 1);
    gpio_put(dc, 1);
    uint64_t v = 0;
    for (int b = 0; b < 40; b++) v = (v << 1) | (uint64_t)pf_bit(sck, mosi, miso, 0);
    if (cs >= 0) gpio_put(cs, 1);
    *out = v;
    for (int s = 0; s <= 24; s++) { uint32_t w = (uint32_t)(v >> s) & 0xFFFF; if (w == 0x9340 || w == 0x9341) return true; }
    return false;
}

static void pf_scan2(void) {
    const uint DC = 20, RST = 21;
    int found = 0, odd = 0;
    printf("SCAN2: MOSI/MISO = GP18/GP17 (and swapped), DC=GP20, RST=GP21; searching SCK and CS...\r\n");
    for (int swap = 0; swap < 2; swap++) {
        uint mosi = swap ? 17 : 18, miso = swap ? 18 : 17;
        for (int i = 0; i < (int)PF_NALL; i++) {
            uint sck = PF_ALL[i];
            if (sck == mosi || sck == miso || sck == DC || sck == RST) continue;
            for (int j = -1; j < (int)PF_NALL; j++) {
                int cs = j < 0 ? -1 : (int)PF_ALL[j];
                if (cs == (int)sck || cs == (int)mosi || cs == (int)miso || cs == (int)DC || cs == (int)RST) continue;
                uint64_t v;
                if (pf_try(sck, mosi, miso, cs, DC, RST, &v)) {
                    found++;
                    printf("FOUND: SCK=GP%u MOSI=GP%u MISO=GP%u CS=%s%d DC=GP20 RST=GP21 (read 0x%010llx)\r\n",
                           sck, mosi, miso, cs < 0 ? "none/" : "GP", cs, (unsigned long long)v);
                } else if (v != 0xFFFFFFFFFFull && v != 0 && odd < 8) {
                    odd++;
                    printf("  (something answered: SCK=GP%u CS=%d MISO=GP%u read 0x%010llx)\r\n", sck, cs, miso, (unsigned long long)v);
                }
            }
        }
    }
    pf_release(PF_ALL, PF_NALL);
    printf(found ? "SCAN2 done: %d match(es).\r\n" : "SCAN2 done: NO display answered (%d). Check display VCC/GND and the MISO wire.\r\n", found);
}
/* END AI GENERATED CODE */
/* END AI GENERATED CODE */

/* BEGIN AI GENERATED CODE (2026-12-08 04:00): "sckscan" - find the display clock wire by colour.
 * Each candidate SCK pin paints the whole screen its own colour. A wrong pin changes nothing,
 * so the colour left on the screen at the end names the right pin. "sck N" sets it directly. */
static void tft_sck_scan(void) {
    static const uint cand[] = {19, 5, 8, 9, 10, 11, 15, 27, 28};
    static const char *name[] = {"RED", "BLUE", "YELLOW", "CYAN", "MAGENTA", "WHITE", "ORANGE", "PURPLE", "GREY"};
    static const uint16_t col[] = {RGB(255,0,0), RGB(0,0,255), RGB(255,255,0), RGB(0,255,255),
                                   RGB(255,0,255), RGB(255,255,255), RGB(255,128,0), RGB(128,0,255), RGB(128,128,128)};
    printf("SCKSCAN: MOSI=GP18 CS=GP22 DC=GP20 RST=GP21. Watch the screen; the colour left at the end names SCK.\r\n");
    for (int i = 0; i < (int)(sizeof cand / sizeof cand[0]); i++) {
        tft_sck = cand[i];
        tft_init();
        fill_rect(0, 0, TFT_W, TFT_H, col[i]);
        printf("SCKSCAN: if the screen is %-7s -> SCK = GP%u\r\n", name[i], cand[i]);
        sleep_ms(1500);
    }
    tft_sck = 19;
    printf("SCKSCAN done. Tell Claude the colour, or send 'sck N' with the matching GP number.\r\n");
}
/* END AI GENERATED CODE */

/* BEGIN AI GENERATED CODE (2026-12-08 04:30): "btn" / "btn free" - find the encoder push-button pin.
 * Every free pin gets a pull-up and any change is printed for 20 s while you press the button.
 * "btn": GP3 stays driven low (the switch return used by this code). "btn free": GP3 is watched too. */
static void btn_watch(bool gp3_free) {
    static const uint w[] = {3, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 27, 28};
    const int n = sizeof w / sizeof w[0];
    bool last[sizeof w / sizeof w[0]];
    for (int i = 0; i < n; i++) {
        if (w[i] == 3 && !gp3_free) continue;
        gpio_init(w[i]); gpio_set_dir(w[i], GPIO_IN); gpio_pull_up(w[i]);
    }
    if (!gp3_free) { gpio_init(3); gpio_set_dir(3, GPIO_OUT); gpio_put(3, 0); }
    sleep_ms(5);
    printf("BTN: watching for 20 s (GP3 %s). Press and release the button a few times.\r\n",
           gp3_free ? "free, pulled up" : "driven LOW as switch return");
    printf("BTN: idle levels:");
    for (int i = 0; i < n; i++) { last[i] = gpio_get(w[i]); if (w[i] != 3 || gp3_free) printf(" GP%u=%d", w[i], last[i]); }
    printf("\r\n");
    absolute_time_t end = make_timeout_time_ms(20000);
    while (absolute_time_diff_us(get_absolute_time(), end) > 0) {
        for (int i = 0; i < n; i++) {
            if (w[i] == 3 && !gp3_free) continue;
            bool v = gpio_get(w[i]);
            if (v != last[i]) {
                last[i] = v;
                printf("BTN: GP%u went %s%s\r\n", w[i], v ? "HIGH" : "LOW",
                       (w[i] == 12 || w[i] == 13) ? "  (encoder A/B - turning?)" : "");
            }
        }
        sleep_ms(2);
    }
    input_init();
    printf("BTN done.\r\n");
}
/* END AI GENERATED CODE */

//Runs one full command typed in the serial monitor (H heat, C cool, O off, A auto, a number for power %, t for target, the pin finder
//commands, etc). A single letter like w or m goes to handle_ui_key, anything else prints "Unknown command"
//
//How the parsing works: `line` is what you typed, with the Enter already taken off (see serial_input below).
//It checks it against each command from top to bottom, the first one that matches runs and then `return`s, so nothing
//under it runs. The C string tools we use here:
//  strcmp(a, b)      compares two strings, gives back 0 if they're exactly the same (so !strcmp(line, "scan")
//                    means "the line is exactly scan")
//  strncmp(a, b, n)  same thing but only checks the first n characters (so !strncmp(line, "sck ", 4) means
//                    "the line starts with sck and a space", whatever's after that is the pin number)
//  strchr("Cc", ch)  looks for the letter ch inside "Cc", it's true (not NULL) if ch is C or c
//  line[1] == '\0'   the 2nd character is the end of the string, so the line is only one character long
//  line + 4          the text starting at the 5th character (skips the first 4 characters of the command)
//  atoi(text)        turns text like "19" into the number 19 (gives 0 if it's not a number)
//  strtol / strtof   also turn text into a whole number / decimal, but they also give back `end`, which points
//                    to the first character they couldn't read (so we can check nothing extra was typed after the number)
static void handle_serial_line(const char *line) {
    /* BEGIN AI GENERATED CODE (2026-12-08 03:20): pin finder commands */
    //"btn" or "btn free" watches every button pin and prints when one changes. line[3] is the character after "btn"
    //(so it's only not zero for "btn free")
    if (!strcmp(line, "btn") || !strcmp(line, "btn free")) { btn_watch(line[3] != 0); return; }
    //"sckscan" tries each free pin as the screen clock (turns the peltier off first)
    if (!strcmp(line, "sckscan")) { tec_stop(); tft_sck_scan(); return; }
    //"sck 19" uses GP19 as the screen clock, atoi(line + 4) reads the number after "sck " and then the screen restarts
    if (!strncmp(line, "sck ", 4)) {
        tft_sck = (uint)atoi(line + 4); tft_init(); fill_rect(0, 0, TFT_W, TFT_H, C_BG);
        printf("Display SCK set to GP%u and display restarted.\r\n", tft_sck);
        return;
    }
    //The rest of the pin finder tests ("scan", "scan2", "pull", "lite" or "lite 18"). Turns the peltier off first since these
    //drive the pins directly. For "lite 18", line[4] isn't the end of the string so atoi(line + 4) gives 18,
    //just "lite" passes -1 which means all the pins
    if (!strcmp(line, "scan") || !strcmp(line, "scan2") || !strcmp(line, "pull") || !strncmp(line, "lite", 4)) {
        tec_stop();
        if (!strcmp(line, "scan")) pf_scan();
        else if (!strcmp(line, "scan2")) pf_scan2();
        else if (!strcmp(line, "pull")) pf_pull_test();
        else pf_lite(line[4] ? atoi(line + 4) : -1);
        input_init();   /* AI EDIT (2026-12-08 05:00): give the button pins their pull-ups back */
        return;
    }
    /* END AI GENERATED CODE */
    /* BEGIN AI GENERATED CODE (2026-12-08 05:00): presentation commands.
     * H heat, C cool, O off (also x), A auto (thermostat to the target), a number sets the power %,
     * debug toggles the detailed output, ? or help shows status and commands. */
    //"?" or "help" prints the status, which button pins are pressed (DOWN), and the list of commands
    if (!strcmp(line, "?") || !strcmp(line, "help")) {
        tec_print_status();
        printf("Mode %s | Peltier %s %u%% | water %.1f F | target %.1f F | button pins:",
               MODE_NAME[mode], tec_direction_name(tec_direction), tec_duty,
               c_to_f(water_c), c_to_f(target_c));
        for (int i = 0; i < BTN_N; i++) printf(" GP%u=%s", BTN_PINS[i], gpio_get(BTN_PINS[i]) ? "up" : "DOWN");
        printf("\r\n");
        puts("Commands: H heat | C cool | O off | A auto | 0-100 power % | t 70 target F (t 21c for C) | w/s target +/-1 F | debug | ?");
        return;
    }
    /* BEGIN AI GENERATED CODE (2026-12-08 05:20): type the target temperature, since the knob may not be connected.
     * "t 70" or "t 70f" = 70 F, "t 21c" = 21 C. Limited to 41-113 F (5-45 C). */
    //Starts with t or T, then a space or a number ("t 70", "t70", "t 21c")
    if ((line[0] == 't' || line[0] == 'T') && (line[1] == ' ' || (line[1] >= '0' && line[1] <= '9'))) {
        char *end;
        float v = strtof(line + 1, &end);           //read the number after the t, `end` points right after it
        while (*end == ' ') end++;                  //skip any spaces after the number
        bool celsius = (*end == 'c' || *end == 'C'); //a c after the number means Celsius, if not it's Fahrenheit
        //Don't accept it if there was no number (end didn't move), or if something other than c/f comes after it
        if (end == line + 1 || (*end && !celsius && *end != 'f' && *end != 'F')) {
            puts("Type the target like: t 70  (F)   or   t 21c  (C)");
            return;
        }
        float c = celsius ? v : (v - 32.0f) * 5.0f / 9.0f;   //the code uses Celsius, so convert F to C
        if (c < TARGET_MIN) c = TARGET_MIN;
        if (c > TARGET_MAX) c = TARGET_MAX;
        target_c = c;
        model_step(0.0f);
        printf("Target -> %.1f F (%.1f C)%s\r\n", c_to_f(target_c), target_c,
               (c != (celsius ? v : (v - 32.0f) * 5.0f / 9.0f)) ? "  (limited to 41-113 F)" : "");
        return;
    }
    /* END AI GENERATED CODE */
    //"debug" turns the detailed serial output on or off
    if (!strcmp(line, "debug")) {
        debug_mode = !debug_mode;
        printf("Debug output %s.\r\n", debug_mode ? "ON (raw sensor, encoder clicks, button edges)" : "OFF");
        return;
    }
    //Just one letter, O or X (upper or lower case), turns everything off
    if (line[1] == '\0' && strchr("OoXx", line[0])) {
        tec_stop();
        serial_override = false;
        mode = M_OFF;
        model_step(0.0f);
        printf("Mode -> OFF (Peltier off)\r\n");
        return;
    }
    //Just one letter, A, auto mode (the thermostat heats or cools to the target at the set power)
    if (line[1] == '\0' && strchr("Aa", line[0])) {
        encoder_duty_setting = serial_power;
        encoder_select_mode(M_AUTO);
        printf("AUTO: heats or cools toward %.1f F at %u%% power.\r\n", c_to_f(target_c), serial_power);
        return;
    }
    //Just one letter, C or H, forces cooling or heating from the serial monitor (this overrides the knob)
    if (line[1] == '\0' && strchr("CcHh", line[0])) {
        bool cool = strchr("Cc", line[0]) != NULL;   //true for C, false for H
        if (!tec_can_run()) {
            puts("Peltier blocked: check the probe reading and faults.");
            return;
        }
        //If we were already going the other direction, stop first so tec_apply does its 500 ms changeover
        if (serial_override && requested_direction != (cool ? TEC_COOLING : TEC_HEATING)) tec_stop();
        serial_override = true;
        requested_direction = cool ? TEC_COOLING : TEC_HEATING;
        requested_duty = serial_power;
        mode = cool ? M_COOL : M_HEAT;
        tec_poll();
        printf("Mode -> %s (Peltier %s at %u%%)\r\n", MODE_NAME[mode], tec_direction_name(requested_direction), serial_power);
        return;
    }
    //Starts with a number, sets the peltier power in percent ("50" = 50%)
    if (line[0] >= '0' && line[0] <= '9') {
        char *end;
        long duty = strtol(line, &end, 10);          //read a normal (base 10) whole number, `end` points right after it
        //*end isn't the end of the string if something else was typed after the number ("50x", "5.5")
        if (*end || duty > 100) { puts("Enter a whole-number power from 0 to 100."); return; }
        serial_power = (uint)duty;
        encoder_duty_setting = serial_power;
        if (serial_override) requested_duty = serial_power;
        else if (mode != M_OFF) encoder_duty = serial_power;
        tec_poll();
        printf("Power set to %u%%%s\r\n", serial_power, mode == M_OFF ? " (used next time you press H, C or A)" : "");
        return;
    }
    /* END AI GENERATED CODE */
    //Just one letter and it's one of the knob/button shortcut keys, so send it to handle_ui_key
    if (line[1] == '\0' && strchr("w+ks-jmofbr", line[0])) {
        handle_ui_key(line[0]);
        return;
    }
    //Nothing above matched
    puts("Unknown command. Enter ? for help.");
}

//Puts the typed characters together into a line, when you hit Enter it runs the line with handle_serial_line (Backspace works, and a line that's too long gets thrown out)
static void serial_input(int ch) {
    //static so these keep their values between calls (this function only gets one character at a time)
    static char line[16];       //the line typed so far (15 characters max plus the '\0' that ends a C string)
    static size_t length;       //how many characters are in it
    static bool overflow;       //true if more than 15 characters were typed
    if (ch == '\r' || ch == '\n') {                 //Enter, so the line is done
        if (overflow) puts("Command too long.");
        else if (length) {
            line[length] = '\0';   //end the string so the str... functions know where it stops
            handle_serial_line(line);
        }
        length = 0;            //start a new line
        overflow = false;
    } else if (ch == '\b' || ch == 127) {           //Backspace (terminals send either 8 or 127), delete the last character
        if (length && !overflow) --length;
    } else if (length < sizeof line - 1) {          //still room, add the character
        line[length++] = (char)ch;
    } else {                                        //no room, remember it overflowed and ignore the rest until Enter
        overflow = true;
    }
}
///Main code section is short on purpose given the simplicity of the program. Every 5 ms the loop just calls the functions that do the work
///(read encoder and button, serial input, temperature sensor, compare the water temp to the target set by the encoder or serial
///to pick heat, cool or stop, update power of peltier, show those changes on the display)
int main(void) {
    tec_init();
    fan_init();
    stdio_init_all();
    tft_init();
    ui_static();
    input_init();
    printf("\r\nThermal bottle UI, LIVE DS18B20 on GP%d. Encoder GP%d/%d, switch GP%d.\r\n"
           "Keys: w/s target, m mode, o on/off, b sensor resolution, r re-detect sensor, f fault test\r\n", PIN_DS, PIN_ENC_A, PIN_ENC_B, PIN_ENC_SW);

    /* BEGIN AI GENERATED CODE (2026-12-08 05:00) */
    puts("Smart Thermal Bottle ready. Commands: H heat | C cool | O off | A auto | 0-100 power % | t 70 target F | w/s target | debug | ?");
    printf("Button accepted on any of:");
    for (int i = 0; i < BTN_N; i++) printf(" GP%u", BTN_PINS[i]);
    printf(" (other leg to GND)\r\n");
    /* END AI GENERATED CODE */

    absolute_time_t next = get_absolute_time();
    uint32_t tick = 0, reads_at_last_sec = 0;
    while (true) {                                    /* 5 ms loop: sensor is polled every pass */
        for (int i = 0; i < 32; ++i) {
            int ch = getchar_timeout_us(0);
            if (ch == PICO_ERROR_TIMEOUT) break;
            serial_input(ch);
        }
        if (tick % 4 == 0) input_poll();              /* encoder + switch every 20 ms */
        sensor_poll();
        if (tick % 20 == 0) model_step(0.1f);   /* controller at 10 Hz */
        tec_poll();
        ui_draw();
        if (++tick % 200 == 0) {                      /* once a second */
            sn_hz = (float)(sn_reads - reads_at_last_sec);
            reads_at_last_sec = sn_reads;
            /* BEGIN AI GENERATED CODE (2026-12-08 05:00): normal mode prints a short line every 2 s; debug prints the raw line */
            if (!debug_mode) {
                if ((tick / 200) % 2 == 0)
                    printf("Water %.1f F (%.1f C) | Mode %s | Peltier %s %u%% | Target %.1f F%s%s\r\n",
                           c_to_f(water_c), water_c, MODE_NAME[mode], tec_direction_name(tec_direction),
                           tec_duty, c_to_f(target_c),
                           fault ? " | FAULT: " : "", fault ? FAULT_NAME[fault] : "");
            } else
            /* END AI GENERATED CODE */
            printf("raw=0x%04X  C=%.4f  F=%.2f  | %.0f reads/s, %lu errors | state=%s mode=%s target=%.1fF\r\n",
                   (uint16_t)sn_raw, water_c, c_to_f(water_c), sn_hz, (unsigned long)sn_errors,
                   STATE_NAME[state], MODE_NAME[mode], c_to_f(target_c));
        }
        next = delayed_by_ms(next, 5);
        sleep_until(next);
    }
}
/* END AI GENERATED CODE */

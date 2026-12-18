/// ===========================================================================
/* BEGIN AI GENERATED CODE (2026-11-12 16:16, revised 16:28) */
/*
 * DS18B20 driver - see ds18b20.h. Timings follow the Maxim DS18B20 datasheet / 1-Wire app notes:
 *   reset: low 480 us, release, sample the presence pulse at ~70 us, finish the 960 us slot
 *   write 1: low 6 us, release 64 us        write 0: low 60 us, release 10 us
 *   read   : low 6 us, release, sample at 15 us, finish the 70 us slot
 * Each bit slot runs with interrupts off so the encoder interrupt cannot stretch it.
 */
/// NOTE: the timing list above is from the first version. The 16:28 fix changed
/// write 1 to 10 us low, write 0 to 65 us low, and the read sample to 13 us (see code).
#include "ds18b20.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"

#define CMD_SKIP_ROM    0xCC
#define CMD_READ_ROM    0x33
#define CMD_CONVERT_T   0x44
#define CMD_READ_SCRATCH 0xBE
#define CMD_WRITE_SCRATCH 0x4E
#define CMD_READ_POWER  0xB4

/* failure counters (inspect with a debugger, or print them): which step of the bus transaction failed */
volatile uint32_t ds_dbg_stuck_low = 0, ds_dbg_no_presence = 0, ds_dbg_rom_bad = 0, ds_dbg_crc_bad = 0, ds_dbg_done_timeout = 0, ds_dbg_zero = 0, ds_dbg_poweron = 0;

static uint     dq;
static uint8_t  rom[8];
static int      resolution = 12;      /* sensor power-up default */
static bool     parasite = false;
static bool     converting = false;
static uint32_t conv_start_us;

/* ---- bus: open-drain emulation (drive low, or release to the pull-up) ---- */
static inline void bus_low(void)     { gpio_put(dq, 0); gpio_set_dir(dq, GPIO_OUT); }
static inline void bus_release(void) { gpio_set_dir(dq, GPIO_IN); }
static inline bool bus_get(void)     { return gpio_get(dq); }

/// RESET: pull the wire low for 480 us, then listen. If the probe pulls the
/// wire low by itself, it is there ("presence pulse").
static bool ow_reset(void) {
    bus_release();
    busy_wait_us_32(5);
    /* the line must be high before we start; a weak pull-up needs time to charge the cable */
    for (int i = 0; i < 100 && !bus_get(); i++) busy_wait_us_32(5);
    if (!bus_get()) { ds_dbg_stuck_low++; return false; }      /* stuck low: no pull-up or a short */
    bus_low();
    busy_wait_us_32(480);
    uint32_t s = save_and_disable_interrupts();
    bus_release();
    busy_wait_us_32(70);
    bool present = !bus_get();                  /* the sensor pulls the line low to say "here" */
    restore_interrupts(s);
    busy_wait_us_32(410);
    if (!present) ds_dbg_no_presence++;
    return present;
}

/// WRITE ONE BIT: a short low pulse means 1, a long low pulse means 0.
/// Interrupts are paused so the knob interrupt cannot stretch the pulse.
static void ow_write_bit(bool one) {
    uint32_t s = save_and_disable_interrupts();
    bus_low();
    busy_wait_us_32(one ? 10 : 65);
    gpio_put(dq, 1);                    /* actively drive high: a fast edge even if the pull-up is weak */
    restore_interrupts(s);
    busy_wait_us_32(one ? 55 : 5);
}

/// READ ONE BIT: pull low for 3 us, let go, look at the wire 13 us later.
/// High = 1, low = 0 (the probe holds it low to send a 0).
static bool ow_read_bit(void) {
    uint32_t s = save_and_disable_interrupts();
    bus_low();
    busy_wait_us_32(3);
    bus_release();
    busy_wait_us_32(10);
    bool v = bus_get();                 /* sampled 13 us after the falling edge */
    restore_interrupts(s);
    busy_wait_us_32(53);
    return v;
}

static void ow_write_byte(uint8_t b, bool power) {
    for (int i = 0; i < 8; i++) { ow_write_bit(b & 1); b >>= 1; }
    if (!power) bus_release();          /* let the pull-up hold the line; power = keep driving it high */
}
static uint8_t ow_read_byte(void) {
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) b |= (uint8_t)ow_read_bit() << i;
    return b;
}

/* Dallas/Maxim CRC-8, polynomial x^8 + x^5 + x^4 + 1 (0x8C reflected) */
/// CRC: a checksum the probe sends with its data. If our own sum does not
/// match, the data was damaged on the wire and we throw it away.
static uint8_t crc8(const uint8_t *d, int n) {
    uint8_t crc = 0;
    while (n--) {
        uint8_t b = *d++;
        for (int i = 0; i < 8; i++) {
            uint8_t mix = (crc ^ b) & 1;
            crc >>= 1;
            if (mix) crc ^= 0x8C;
            b >>= 1;
        }
    }
    return crc;
}

uint32_t ds18b20_conv_ms(int bits) {
    switch (bits) { case 9: return 94; case 10: return 188; case 11: return 375; default: return 750; }
}
int  ds18b20_resolution(void) { return resolution; }
bool ds18b20_parasite(void)   { return parasite; }
const uint8_t *ds18b20_rom(void) { return rom; }

/// INIT: find the probe, read its 8-byte ID, and check that it is a DS18B20
/// (family code 0x28). Tries 3 times. Called once at start-up with GP26.
bool ds18b20_init(uint pin) {
    dq = pin;
    gpio_init(dq);
    gpio_pull_up(dq);                   /* backup only: the external 4.7 k is what makes 1-Wire reliable */
    bus_release();
    converting = false;

    for (int attempt = 0; attempt < 3; attempt++) {
        if (!ow_reset()) continue;
        ow_write_byte(CMD_READ_ROM, false);
        for (int i = 0; i < 8; i++) rom[i] = ow_read_byte();
        if (rom[0] != 0x28 || crc8(rom, 7) != rom[7]) { ds_dbg_rom_bad++; continue; }   /* 0x28 = DS18B20 family code */

        /* Read Power Supply: a parasite-powered part pulls the line low during the read slot */
        if (!ow_reset()) continue;
        ow_write_byte(CMD_SKIP_ROM, false);
        ow_write_byte(CMD_READ_POWER, false);
        parasite = !ow_read_bit();
        return true;
    }
    return false;
}

/// RESOLUTION: 9 bits = 0.5 C steps and fast (94 ms). 12 bits = 0.0625 C
/// steps and slow (750 ms). The final firmware uses 9 bits.
bool ds18b20_set_resolution(int bits) {
    if (bits < 9) bits = 9;
    if (bits > 12) bits = 12;
    uint8_t cfg = 0x1F | (uint8_t)((bits - 9) << 5);      /* config register: 0 R1 R0 1 1 1 1 1 */
    if (!ow_reset()) return false;
    ow_write_byte(CMD_SKIP_ROM, false);
    ow_write_byte(CMD_WRITE_SCRATCH, false);
    ow_write_byte(0x4B, false);                                  /* TH (alarm high, factory value) */
    ow_write_byte(0x46, false);                                  /* TL (alarm low, factory value) */
    ow_write_byte(cfg, false);

    /* read it back to be sure */
    uint8_t sp[9];
    if (!ow_reset()) return false;
    ow_write_byte(CMD_SKIP_ROM, false);
    ow_write_byte(CMD_READ_SCRATCH, false);
    for (int i = 0; i < 9; i++) sp[i] = ow_read_byte();
    if (crc8(sp, 8) != sp[8] || sp[4] != cfg) return false;
    resolution = bits;
    return true;
}

/// START: tell the probe to measure. This returns at once; the program keeps
/// running the screen and knob while the probe works.
bool ds18b20_start(void) {
    if (!ow_reset()) return false;
    ow_write_byte(CMD_SKIP_ROM, false);
    ow_write_byte(CMD_CONVERT_T, parasite);      /* parasite: the line stays driven high (strong pull-up) while it converts */
    conv_start_us = time_us_32();
    converting = true;
    return true;
}

/// DONE?: called every loop. Returns true when the measurement is ready.
bool ds18b20_done(void) {
    if (!converting) return false;
    uint32_t elapsed = time_us_32() - conv_start_us;
    if (parasite) {                                       /* cannot poll: wait out the datasheet time */
        if (elapsed < ds18b20_conv_ms(resolution) * 1000u) return false;
        bus_release();
        converting = false;
        return true;
    }
    if (elapsed < 20000u) return false;                   /* nothing converts in under ~20 ms */
    if (ow_read_bit()) { converting = false; return true; }          /* reads 1 when finished */
    if (elapsed > ds18b20_conv_ms(resolution) * 1000u * 2u + 50000u) { /* never finished: give up */
        converting = false;
        ds_dbg_done_timeout++;
        return true;                                      /* let read_raw fail its CRC / sanity check */
    }
    return false;
}

/// READ: get the 9 bytes, check them, and return the temperature in 1/16 C.
/// Rejects: all zeros (wire stuck low), bad CRC, and 85 C (the power-on value).
bool ds18b20_read_raw(int16_t *raw) {
    uint8_t sp[9];
    for (int attempt = 0; attempt < 3; attempt++) {           /* the scratchpad can simply be read again */
        if (!ow_reset()) continue;
        ow_write_byte(CMD_SKIP_ROM, false);
        ow_write_byte(CMD_READ_SCRATCH, false);
        for (int i = 0; i < 9; i++) sp[i] = ow_read_byte();
        ow_reset();                                           /* end the transaction */

        bool all_zero = true;
        for (int i = 0; i < 9; i++) if (sp[i]) all_zero = false;
        if (all_zero) { ds_dbg_zero++; continue; }            /* a bus stuck low reads 00..00, which has a valid CRC */
        if (crc8(sp, 8) != sp[8]) { ds_dbg_crc_bad++; continue; }
        if (sp[0] == 0x50 && sp[1] == 0x05 && sp[6] == 0x0C) { ds_dbg_poweron++; return false; }   /* the 85 C power-on value */

        int16_t r = (int16_t)((sp[1] << 8) | sp[0]);
        int undefined_bits = 12 - resolution;                 /* low bits are undefined below 12-bit */
        r &= (int16_t)~((1 << undefined_bits) - 1);
        *raw = r;
        return true;
    }
    return false;
}

/// CONVERT: raw count / 16 = degrees C.
float ds18b20_raw_to_c(int16_t raw) { return raw / 16.0f; }
/* END AI GENERATED CODE */

/*
 * DS18B20 1-Wire digital thermometer driver for the Pico (bit-banged, single sensor on the bus).
 *
 * Wiring: DQ -> the GPIO you pass to ds18b20_init(), with a 4.7 k pull-up to 3.3 V.
 *         VDD -> 3.3 V (or tie VDD to GND for "parasite power"; both modes are handled).
 *         GND -> GND.
 *
 * Use (non-blocking, call from a loop):
 *     ds18b20_init(15);                 // finds the sensor, reads its ROM, detects its power mode
 *     ds18b20_set_resolution(9);        // 9..12 bits = 0.5 / 0.25 / 0.125 / 0.0625 C per step
 *     ds18b20_start();                  // begin a conversion
 *     if (ds18b20_done()) {             // true when the conversion has finished
 *         int16_t raw;
 *         if (ds18b20_read_raw(&raw)) c = ds18b20_raw_to_c(raw);   // CRC-checked
 *         ds18b20_start();              // and go again
 *     }
 */
#ifndef DS18B20_H
#define DS18B20_H

#include <stdint.h>
#include <stdbool.h>
#include "pico/stdlib.h"

bool     ds18b20_init(uint pin);                 /* true if a DS18B20 answered and its ROM CRC is good */
bool     ds18b20_set_resolution(int bits);       /* 9..12; verified by reading the scratchpad back */
bool     ds18b20_start(void);                    /* Skip ROM + Convert T; false if the bus did not answer */
bool     ds18b20_done(void);                     /* conversion finished (polls the sensor, or times it if parasite powered) */
bool     ds18b20_read_raw(int16_t *raw);         /* read the 9-byte scratchpad, check CRC, return the raw 1/16 C count */
float    ds18b20_raw_to_c(int16_t raw);          /* raw count -> degrees Celsius (raw / 16) */
uint32_t ds18b20_conv_ms(int bits);              /* datasheet conversion time for a resolution */
int      ds18b20_resolution(void);
bool     ds18b20_parasite(void);
const uint8_t *ds18b20_rom(void);                /* 8-byte ROM code: family 0x28, 48-bit serial, CRC */

static inline float c_to_f(float c) { return c * 9.0f / 5.0f + 32.0f; }
static inline float f_to_c(float f) { return (f - 32.0f) * 5.0f / 9.0f; }

#endif

/*
 * Acoustic modem transmitter (Pico A): OOK / ASK / BFSK / 8-FSK / BPSK. Pair with receiver.c on Pico B.
 * Same TX code as final_project.c without the receiver.
 *
 * TX: 50 kHz timer ISR -> DDS sine -> MCP4822 channel A -> aux out socket (speaker or cable).
 *     OOK: 1 = tone on, 0 = off. ASK: 1 = amplitude 2047, 0 = 1023. BFSK: 1 = MARK_HZ, 0 = SPACE_HZ.
 *     8-FSK: 3 bits per symbol pick 1 of 8 tones. BPSK: 1 = carrier at 0°, 0 = carrier at 180°.
 *     Amplitude ramps (1.28 ms full fade) so amplitude changes do not click (BPSK phase flips are instant);
 *     the phase accumulator never resets.
 * Message, MSB first: preamble (8 OOK symbols: 1010 + mode code) | packet count N |
 *     N x [byte count | payload (32 bytes, last packet the rest) | CRC-16 over count + payload].
 *     Packet 0's CRC also covers N. Packets follow back to back.
 * Serial: "1:OOK", "2:ASK", "3:BFSK", "4:MFSK" or "5:BPSK" selects the TX mode; any other line is sent in that mode.
 *     "noise:<0-7>" adds noise to the TX output at a set SNR (0 = off) for error-rate testing.
 * Threads (core 0): serial input -> framing, LED (1 Hz blink idle, solid while sending). ISR: one DAC sample every 20 us.
 * SYM_RATE, tones, preamble codes and framing must match receiver.c.
 * Serial: UART0 (GPIO 0/1), 115200 baud.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/spi.h"
#include "hardware/timer.h"
#include "hardware/irq.h"
#include "pt_cornell_rp2040_v1_4.h"

// Pins
#define PIN_CS   5
#define PIN_SCK  6
#define PIN_MOSI 7
#define PIN_LDAC 8
#define ISR_GPIO 2              // high during the TX ISR (scope probe)
#define LED_PIN  25
#define SPI_PORT spi0

// TX
#define FS_TX        50000      // DAC sample rate (Hz)
#define DELAY        (1000000 / FS_TX)
#define ALARM_NUM    0
#define ALARM_IRQ    timer_hardware_alarm_get_irq_num(timer_hw, ALARM_NUM)
#define DAC_CONFIG_A 0x3000     // channel A, 1x gain, active
#define SYM_RATE     50         // symbols/s: 25, 50 or 100 (8-FSK: 3 bits per data symbol)
#define TX_SPS       (FS_TX / SYM_RATE)
#define AMP_STEP     32         // fade speed, 64-sample (1.28 ms) on/off ramp

// Modulation parameters
#define TONE_HZ      2000       // preamble, OOK, ASK and BPSK carrier; multiple of 200 Hz, so every block starts at the same carrier phase (BPSK)
#define MARK_HZ      1200       // BFSK 1; multiples of 200 Hz keep 125-sample blocks orthogonal
#define SPACE_HZ     2200       // BFSK 0
#define MFSK_F0      2200       // 8-FSK tone 0; tone s = MFSK_F0 + s * MFSK_DF (2200..3600 Hz, avoids the 2 kHz start tone)
#define MFSK_DF      200        // 8-FSK tone spacing
#define AMP_MAX      2047       // DAC swing around mid-scale: OOK on, ASK 1, BFSK, 8-FSK, BPSK
#define ASK_LO       1023       // ASK 0
#define INCR(f)      ((uint32_t)((f) * 4294967296.0 / FS_TX))   // DDS phase step for frequency f

// Framing
#define MAX_LEN      32         // payload bytes per packet
#define MAX_PKTS     8          // 254-char serial line / 32
#define PRE_LEN      8          // preamble symbols
#define MAX_SYMS     (PRE_LEN + 8 + MAX_PKTS * 8 * (MAX_LEN + 3) + 2)   // bits: + N, each packet (count, payload, 2 CRC bytes), 8-FSK pad

enum { OOK = 1, ASK, BFSK, MFSK, BPSK };
static const char *mode_name[] = {"?", "OOK", "ASK", "BFSK", "MFSK", "BPSK"};

// Preamble: sync 1010 + 4-bit mode code (OOK 0011, ASK 0101, BFSK 0110, 8-FSK 1001, BPSK 1010; any two differ in >= 2 bits)
static const uint8_t preamble[] = {0, 0xA3, 0xA5, 0xA6, 0xA9, 0xAA};

static int16_t sin_table[256];  // Q15
static uint32_t phase_incr = INCR(TONE_HZ);
static uint32_t phase, alarm_target;
static int amp;

static volatile uint8_t tx_syms[MAX_SYMS];   // one bit per entry
static volatile int tx_nsyms, tx_idx, tx_left, tx_mode = OOK;
static volatile bool tx_busy;

// Noise injection (TX): level -> SNR per sample in dB (signal power / noise power); level 0 = off
static const int8_t noise_snr_db[] = {0, 20, 10, 6, 3, 0, -3, -6};
static volatile int tx_gain = 32768, tx_noise_a;   // signal scale (Q15, 32768 = full) and noise half-width a
static int noise_level;

// Noise: sum of 4 uniforms in [-a, a] from a xorshift32 generator: near-Gaussian, rms = 2a/sqrt(3), peak = 4a; 0 when a = 0
static inline int noise(int a) {
    static uint32_t x = 1;
    int n = -4 * a;
    for (int i = 0; i < 2; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        n += (int)(((x & 0xFFFF) * (uint32_t)(2 * a + 1)) >> 16) + (int)(((x >> 16) * (uint32_t)(2 * a + 1)) >> 16);
    }
    return n;
}

// 50 kHz: next DAC sample. Alarm is re-armed from its own target so the rate does not drift.
static void alarm_irq(void) {
    hw_clear_bits(&timer_hw->intr, 1u << ALARM_NUM);
    alarm_target += DELAY;
    if ((int32_t)(alarm_target - timer_hw->timerawl) <= 0) alarm_target = timer_hw->timerawl + DELAY;
    timer_hw->alarm[ALARM_NUM] = alarm_target;
    gpio_put(ISR_GPIO, 1);

    int target = 0;
    uint32_t flip = 0;      // BPSK phase offset added to the output only
    if (tx_busy) {
        /*Step: Bits to tone */
        // Modulation: current bit(s) -> amplitude (OOK, ASK), frequency (BFSK, 8-FSK) or phase (BPSK); the preamble is always OOK
        int bit = tx_syms[tx_idx], m = (tx_idx < PRE_LEN) ? OOK : tx_mode;
        phase_incr = INCR(TONE_HZ);
        target = AMP_MAX;
        if (m == OOK) target = bit ? AMP_MAX : 0;                                // OOK: tone on / off
        else if (m == ASK) target = bit ? AMP_MAX : ASK_LO;                      // ASK: full / half amplitude
        else if (m == BFSK) phase_incr = bit ? INCR(MARK_HZ) : INCR(SPACE_HZ);   // BFSK: mark / space tone
        else if (m == MFSK)                                                      // 8-FSK: 3 bits (MSB first) pick tone s
            phase_incr = INCR(MFSK_F0) + (bit * 4 + tx_syms[tx_idx + 1] * 2 + tx_syms[tx_idx + 2]) * INCR(MFSK_DF);
        else flip = bit ? 0 : 0x80000000u;                                       // BPSK: 1 = 0°, 0 = 180° (half a cycle)
        if (--tx_left == 0) {
            tx_left = TX_SPS;
            tx_idx += (m == MFSK) ? 3 : 1;   // 8-FSK consumes 3 bits per symbol
            if (tx_idx >= tx_nsyms) tx_busy = false;
        }
    }
    int d = target - amp;   // ramp toward target, landing on it exactly
    amp += (d > AMP_STEP) ? AMP_STEP : (d < -AMP_STEP) ? -AMP_STEP : d;

    phase += phase_incr;   // phase never resets: tone stays continuous across FSK switches and is the BPSK reference
    int s = (sin_table[(phase + flip) >> 24] * amp) >> 15;   // signal sample, -amp..amp
    s = ((s * tx_gain) >> 15) + noise(tx_noise_a);           // Noise injection: scale signal down, add noise (off: unchanged)
    uint16_t dac = DAC_CONFIG_A | (2048 + s);

    // SPI TX
    spi_write16_blocking(SPI_PORT, &dac, 1);
    gpio_put(ISR_GPIO, 0);
}

// Checksum: CRC-16-CCITT (poly 0x1021, start 0xFFFF). Adds one byte, MSB first, to the running remainder.
static uint16_t crc16(uint16_t crc, uint8_t b) {
    crc ^= b << 8;
    for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    return crc;
}

// Appends the low nbits of v to tx_syms (one bit per entry) at index n, MSB first; returns the new bit count.
static int put_bits(int n, uint32_t v, int nbits) {
    while (nbits--) tx_syms[n++] = (v >> nbits) & 1;
    return n;
}

static PT_THREAD(protothread_serial(struct pt *pt)) {
    PT_BEGIN(pt);
    while (1) {
        // Step: Text Input -> TX
        sprintf(pt_serial_out_buffer, "TX> ");
        serial_write;
        serial_read;
        pt_serial_in_buffer[pt_buffer_size - 1] = 0;   // 255 chars without Enter leave no terminator
        static int len, n, npk;
        len = strlen(pt_serial_in_buffer);
        if (len == 0) continue;

        // Step: Mode command: "1:OOK" ... "5:BPSK" (any case, "2: ASK" and "3::BFSK" also work) sets the TX mode; anything else is a message
        int m;
        char name[8], extra;
        if (sscanf(pt_serial_in_buffer, "%d %*[:]%7s %c", &m, name, &extra) == 2 &&
            m >= OOK && m <= BPSK && !strcasecmp(name, mode_name[m])) {
            tx_mode = m;
            printf("Mode: %s\n", mode_name[m]);
            continue;
        }

        // Step: Noise command: "noise:<0-7>" (any case) sets the TX noise level; signal peak + noise peak (4a) always fit the DAC
        if (!strncasecmp(pt_serial_in_buffer, "noise", 5) && sscanf(pt_serial_in_buffer + 5, " %*[:]%d %c", &m, &extra) == 1) {
            if (m < 0 || m > 7) {
                printf("Noise levels: 0 (off) to 7\n");
                continue;
            }
            float r = m ? 1.0f / sqrtf(2.0f * powf(10.0f, noise_snr_db[m] / 10.0f)) : 0.0f;   // noise rms / signal peak
            float A = (AMP_MAX - 2) / (1.0f + 2.0f * sqrtf(3.0f) * r);                        // signal peak, leaves room for 4a
            noise_level = m;
            tx_gain = m ? (int)(32768.0f * A / AMP_MAX) : 32768;
            tx_noise_a = (int)(0.866f * r * A);                                                 // a = rms * sqrt(3) / 2
            if (m) printf("Noise: level %d = %d dB SNR (signal peak %d, noise rms %d DAC codes)\n", m, noise_snr_db[m], tx_gain * AMP_MAX >> 15, (int)(1.1547f * tx_noise_a));
            else printf("Noise: off\n");
            continue;
        }

        // Step: Framing: preamble (always OOK), then packet count N
        npk = (len + MAX_LEN - 1) / MAX_LEN;
        n = put_bits(0, preamble[tx_mode], PRE_LEN);
        n = put_bits(n, npk, 8);

        // Step: Bytes to bits: each packet is byte count, payload, checksum, MSB first
        for (int p = 0; p < npk; p++) {
            int cnt = (p < npk - 1) ? MAX_LEN : len - p * MAX_LEN;
            uint16_t crc = crc16(p ? 0xFFFF : crc16(0xFFFF, npk), cnt);   // Checksum: count (packet 0 also N)
            n = put_bits(n, cnt, 8);
            for (int i = 0; i < cnt; i++) {
                uint8_t byte = pt_serial_in_buffer[p * MAX_LEN + i];
                crc = crc16(crc, byte);                                     // Checksum: payload
                n = put_bits(n, byte, 8);
            }
            n = put_bits(n, crc, 16);                                       // Checksum: appended
        }
        if (tx_mode == MFSK) while ((n - PRE_LEN) % 3) tx_syms[n++] = 0;   // 8-FSK: pad data bits to whole 3-bit symbols
        int nsym = (tx_mode == MFSK) ? PRE_LEN + (n - PRE_LEN) / 3 : n;

        // Step: Hand-off to the ISR: sets tx_busy, so the ISR will start sending the symbols.
        tx_nsyms = n;
        tx_idx = 0;
        tx_left = TX_SPS;
        tx_busy = true;
        printf("TX [%s, noise %d]: %d bytes, %d packets, %d total bits, %d symbols, %.2f s\n", mode_name[tx_mode], noise_level, len, npk, n, nsym, (float)nsym / SYM_RATE);
        PT_YIELD_UNTIL(pt, !tx_busy);
        PT_YIELD_usec(20000);   // silent gap so the next start symbol is a rising edge
    }
    PT_END(pt);
}

static PT_THREAD(protothread_led(struct pt *pt)) {
    PT_BEGIN(pt);
    while (1) {
        gpio_put(LED_PIN, tx_busy || (time_us_32() / 500000) % 2);
        PT_YIELD_usec(10000);
    }
    PT_END(pt);
}

int main(void) {
    stdio_init_all();

    spi_init(SPI_PORT, 20000000);
    spi_set_format(SPI_PORT, 16, 0, 0, 0);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_CS, GPIO_FUNC_SPI);
    gpio_init(PIN_LDAC);
    gpio_set_dir(PIN_LDAC, GPIO_OUT);
    gpio_put(PIN_LDAC, 0);
    gpio_init(ISR_GPIO);
    gpio_set_dir(ISR_GPIO, GPIO_OUT);
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    // Sine table in Q15, so amp is the DAC swing directly: 2047 (full) or 1023 (half)
    for (int i = 0; i < 256; i++) sin_table[i] = (int16_t)(32767.0f * sinf(2.0f * (float)M_PI * i / 256.0f));

    hw_set_bits(&timer_hw->inte, 1u << ALARM_NUM);
    irq_set_exclusive_handler(ALARM_IRQ, alarm_irq);
    irq_set_enabled(ALARM_IRQ, true);
    alarm_target = timer_hw->timerawl + DELAY;
    timer_hw->alarm[ALARM_NUM] = alarm_target;

    printf("\nModem transmitter: %d symbols/s; mode lines 1:OOK 2:ASK 3:BFSK 4:MFSK 5:BPSK (default OOK); noise:0-7 (default 0)\n", SYM_RATE);
    pt_add_thread(protothread_led);
    pt_add_thread(protothread_serial);
    pt_schedule_start;
}

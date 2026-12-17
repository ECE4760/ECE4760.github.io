/*
 * Acoustic modem receiver (Pico B): decodes OOK / ASK / BFSK / 8-FSK / BPSK sent by transmitter.c on Pico A.
 * Same RX code as final_project.c without the transmitter.
 *
 * RX: aux in (mic or cable) -> GPIO 26 (ADC0), sampled at 25 kHz by DMA into a ring buffer (no CPU, no interrupts).
 *     Goertzel (amplitude and phase) per 125-sample block; a rising edge at TONE_HZ marks the start of a message.
 *     The preamble names the mode, so the receiver needs no mode command.
 * Message, MSB first: preamble (8 OOK symbols: 1010 + mode code) | packet count N |
 *     N x [byte count | payload (32 bytes, last packet the rest) | CRC-16 over count + payload].
 *     Packet 0's CRC also covers N. Timing comes only from the start edge; packets follow back to back.
 * Threads (core 0): RX decoder, LED (1 Hz blink idle, solid while receiving a message).
 * SYM_RATE, tones, preamble codes and framing must match transmitter.c.
 * Serial (output only): UART0 (GPIO 0/1), 115200 baud.
 */

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <complex.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "pt_cornell_rp2040_v1_4.h"

// Pins
#define LED_PIN  25
#define ADC_CHAN 0              // ADC0 = GPIO 26

// Shared with transmitter.c (must match)
#define SYM_RATE     50         // symbols/s: 25, 50 or 100 (8-FSK: 3 bits per data symbol)
#define TONE_HZ      2000       // preamble, OOK, ASK and BPSK carrier; multiple of 200 Hz, so every block starts at the same carrier phase (BPSK)
#define MARK_HZ      1200       // BFSK 1; multiples of 200 Hz keep 125-sample blocks orthogonal
#define SPACE_HZ     2200       // BFSK 0
#define MFSK_F0      2200       // 8-FSK tone 0; tone s = MFSK_F0 + s * MFSK_DF (2200..3600 Hz, avoids the 2 kHz start tone)
#define MFSK_DF      200        // 8-FSK tone spacing
#define AMP_MAX      2047       // TX amplitude of an ASK 1
#define ASK_LO       1023       // TX amplitude of an ASK 0; with AMP_MAX sets ASK_TH
#define MAX_LEN      32         // payload bytes per packet
#define MAX_PKTS     8          // 254-char serial line / 32
#define PRE_LEN      8          // preamble symbols

// RX
#define FS_RX     25000         // half the 50 kHz DAC rate: DAC images at 50 kHz ± f alias back onto f
#define BLOCK     125           // 5 ms; every multiple of 200 Hz (and DC) fits whole cycles, so no leakage
#define BPS       (FS_RX / BLOCK / SYM_RATE)   // blocks per symbol
#define RING_BITS 13            // 8 KB ring = 4096 samples (164 ms)
#define RING_LEN  (1 << (RING_BITS - 1))
#define START_AMP 200.0f        // tone amplitude (ADC LSB) that marks a start symbol; full scale ≈ 1270
#define ASK_TH    ((AMP_MAX + ASK_LO) / (2.0f * AMP_MAX))   // ASK threshold: midpoint of the two levels, relative to full scale (0.75)

enum { OOK = 1, ASK, BFSK, MFSK, BPSK };
static const char *mode_name[] = {"?", "OOK", "ASK", "BFSK", "MFSK", "BPSK"};

// Preamble: sync 1010 + 4-bit mode code (OOK 0011, ASK 0101, BFSK 0110, 8-FSK 1001, BPSK 1010; any two differ in >= 2 bits)
static const uint8_t preamble[] = {0, 0xA3, 0xA5, 0xA6, 0xA9, 0xAA};

static uint16_t ring[RING_LEN] __attribute__((aligned(2 * RING_LEN)));
static int rx_dma;

// RX state shared by protothread_rx (timing, demodulation) and rx_bit (framing)
static int blk = -1;            // blocks since start edge; -1 = waiting for a message
static int nb, mode;            // bits received in this message, mode named by its preamble
static float ref;               // start-symbol amplitude (full-scale level)
static char line[400], syms[128];   // display: bits of the current output line, 8-FSK symbol values (0-7) received meanwhile
static int ln, sn;

// Display: prints the 8-FSK symbol values (if any), then the finished bits line below them
static void rx_line(void) {
    if (sn) printf("RX symbols: %.*s\n", sn, syms);
    printf("%.*s\n", ln, line);
    ln = sn = 0;
}

// ADC free-runs at FS_RX; DMA writes 12-bit samples endlessly into the ring.
static void rx_init(void) {
    /* Step: Sampling ADC at 25 kHz */
    adc_init();
    adc_gpio_init(26 + ADC_CHAN);
    adc_select_input(ADC_CHAN);
    adc_fifo_setup(true, true, 1, false, false);
    adc_set_clkdiv(48000000 / FS_RX - 1);   // period = 1 + div cycles of 48 MHz

    rx_dma = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(rx_dma);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, RING_BITS);
    channel_config_set_dreq(&c, DREQ_ADC);
    dma_channel_configure(rx_dma, &c, ring, &adc_hw->fifo, dma_encode_endless_transfer_count(), true);
    adc_run(true);
}

static inline uint32_t rx_write_index(void) {
    return (dma_hw->ch[rx_dma].write_addr - (uint32_t)ring) / 2;
}

// Goertzel: tone f over the 125-sample block at ring index i, as a complex DFT bin.
// |z| = amplitude in ADC LSB (0 = no tone, 1270 = full scale); arg(z) = phase, used by BPSK.
// A filter that resonates at one frequency, so it ignores DC and other multiples of 200 Hz.
static float complex goertzel(uint32_t i, float f) {
    float w = 2.0f * (float)M_PI * f / FS_RX, coeff = 2.0f * cosf(w), s1 = 0.0f, s2 = 0.0f;
    for (int n = 0; n < BLOCK; n++) {
        float s = ring[(i + n) & (RING_LEN - 1)] + coeff * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return (s1 - s2 * (cosf(w) - I * sinf(w))) * (2.0f / BLOCK);
}

// Checksum: CRC-16-CCITT (poly 0x1021, start 0xFFFF). Adds one byte, MSB first, to the running remainder.
static uint16_t crc16(uint16_t crc, uint8_t b) {
    crc ^= b << 8;
    for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    return crc;
}

// Framing (RX): one demodulated bit -> bytes -> preamble -> mode, packet count N, then packets (count, payload, CRC check).
// Sets blk = -1 (back to waiting) when the message ends or is rejected.
static void rx_bit(int bit) {
    static int npk, p, pos, cnt, nok;   // packet count, packet, byte in packet, byte count, packets OK
    static uint8_t byte;
    static uint16_t crc;
    static char msg[MAX_PKTS * MAX_LEN + 1];
    byte = (byte << 1) | bit;
    line[ln++] = '0' + bit;                            // display, space after each byte
    if (nb % 8 == 7) line[ln++] = ' ';
    if (++nb % 8) return;                              // byte not complete yet
    if (nb == PRE_LEN) { // Step: Preamble -> mode
        for (mode = BPSK; mode && byte != preamble[mode]; mode--);   // exact match, else mode = 0
        if (mode) ln += sprintf(line + ln, "[%s] ", mode_name[mode]);
        else {
            rx_line();
            printf("RX: unknown preamble\n");
            blk = -1;
        }
    } else if (nb == PRE_LEN + 8) { // Step: Packet count N
        npk = byte;
        p = pos = nok = 0;
        crc = crc16(0xFFFF, npk);   // Checksum: packet 0 also covers N
        if (npk >= 1 && npk <= MAX_PKTS) {
            ln += sprintf(line + ln, "(%d packets)", npk);
            rx_line();
        } else {
            rx_line();
            printf("RX: bad header\n");
            blk = -1;
        }
    } else { // Step: Bits to characters: pos 0 = count, then payload, then 2 CRC bytes
        crc = crc16(crc, byte);   // Checksum: runs over the received CRC too, so 0 when intact
        if (pos == 0) cnt = (p < npk - 1) ? MAX_LEN : (byte >= 1 && byte <= MAX_LEN) ? byte : 1;   // non-final packets are always full
        else if (pos <= cnt) msg[p * MAX_LEN + pos - 1] = byte;
        if (++pos == cnt + 3) { // Step: Packet check
            ln += sprintf(line + ln, crc ? "CRC FAIL" : "OK");
            rx_line();
            if (crc) memset(msg + p * MAX_LEN, '?', cnt);
            else nok++;
            pos = 0;
            crc = 0xFFFF;
            if (++p == npk) { // Step: Text out
                msg[(npk - 1) * MAX_LEN + cnt] = 0;
                printf("RX [%s]: \"%s\" (%d/%d packets OK, tone %.0f threshold)\n", mode_name[mode], msg, nok, npk, ref);
                blk = -1;
            }
        }
    }
}

// Decides symbol k at block k*BPS + BPS/2 after the start edge (fully inside the symbol when BPS >= 4).
static PT_THREAD(protothread_rx(struct pt *pt)) {
    PT_BEGIN(pt);
    static uint32_t rd;
    static int k;
    static float prev;
    static float complex zref;   // BPSK phase reference: carrier of a 1
    rd = rx_write_index();
    while (1) {
        // Step: Block measurement
        PT_YIELD_UNTIL(pt, ((rx_write_index() - rd) & (RING_LEN - 1)) >= BLOCK);
        float complex z = goertzel(rd, TONE_HZ);   // 2 kHz: start sync, OOK, ASK, BPSK
        float a = cabsf(z);

        // Step: Start sync
        if (blk < 0) {
            if (a > START_AMP && prev <= START_AMP) blk = 0;
        } else if (blk == BPS / 2 - 1 && a <= START_AMP) {
            blk = -1;   // start symbol is off at its middle: the edge was a glitch (e.g. an FSK fade-out)
        } else if (++blk % BPS == BPS / 2) {  // Step: Bit timing
            k = blk / BPS;
            // Step: Reference level
            if (k == 0) {
                ref = a;    // start symbol sets the full-scale level for the OOK and ASK thresholds
                zref = z;   // and the BPSK phase reference (the start symbol is sent at 0°)
                nb = 0;
                ln = sprintf(line, "RX bits: ");
                sn = 0;
            }
            // Step: Demodulation: symbol -> sym (nbits bits, MSB first); the preamble is OOK, then the mode it names
            int m = (k < PRE_LEN) ? OOK : mode, sym = 0, nbits = 1;
            if (m == OOK) sym = a > 0.5f * ref;                       // OOK: above half the on-level
            else if (m == ASK) sym = a > ASK_TH * ref;                // ASK: above the midpoint of the two levels
            else if (m == BFSK) sym = cabsf(goertzel(rd, MARK_HZ)) > cabsf(goertzel(rd, SPACE_HZ));   // BFSK: stronger tone wins
            else if (m == MFSK) {                                     // 8-FSK: index of the strongest of 8 tones = 3 bits
                float best = 0.0f;
                nbits = 3;
                for (int s = 0; s < 8; s++) {
                    float e = cabsf(goertzel(rd, MFSK_F0 + s * MFSK_DF));
                    if (e > best) {
                        best = e;
                        sym = s;
                    }
                }
                syms[sn++] = '0' + sym;                               // symbol value, printed above its decoded bits
            } else {                                                  // BPSK: 1 if in phase with the reference, 0 if opposite
                sym = crealf(z * conjf(zref)) > 0.0f;
                zref = 0.75f * zref + 0.25f * (sym ? z : -z);         // follow slow phase drift (e.g. two Picos' clocks)
            }
            for (int j = nbits - 1; j >= 0 && blk >= 0; j--) rx_bit((sym >> j) & 1);   // Framing
        }
        prev = a;
        rd = (rd + BLOCK) & (RING_LEN - 1);   // advanced last: the FSK Goertzels above read the same block
    }
    PT_END(pt);
}

static PT_THREAD(protothread_led(struct pt *pt)) {
    PT_BEGIN(pt);
    while (1) {
        gpio_put(LED_PIN, blk >= 0 || (time_us_32() / 500000) % 2);   // solid while a message is being received
        PT_YIELD_usec(10000);
    }
    PT_END(pt);
}

int main(void) {
    stdio_init_all();
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    rx_init();

    printf("\nModem receiver: %d symbols/s; prints each decoded message\n", SYM_RATE);
    pt_add_thread(protothread_led);
    pt_add_thread(protothread_rx);
    pt_schedule_start;
}

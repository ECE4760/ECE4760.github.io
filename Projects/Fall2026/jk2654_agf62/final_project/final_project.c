/*
 * Acoustic modem: OOK / ASK / BFSK / 8-FSK / BPSK loopback on one Pico 2.
 *
 * TX: 50 kHz timer ISR -> DDS sine -> MCP4822 channel A -> aux out socket.
 *     OOK: 1 = tone on, 0 = off. ASK: 1 = amplitude 2047, 0 = 1023. BFSK: 1 = MARK_HZ, 0 = SPACE_HZ.
 *     8-FSK: 3 bits per symbol pick 1 of 8 tones. BPSK: 1 = carrier at 0°, 0 = carrier at 180°.
 *     Amplitude ramps (1.28 ms full fade) so amplitude changes do not click (BPSK phase flips are instant);
 *     the phase accumulator never resets.
 * RX: aux in socket -> GPIO 26 (ADC0), sampled at 25 kHz by DMA into a ring buffer.
 *     Goertzel (amplitude and phase) per 125-sample block; a rising edge at TONE_HZ marks the start of a message.
 * Message, MSB first: preamble (8 OOK symbols: 1010 + mode code) | packet count N |
 *     N x [byte count | payload (32 bytes, last packet the rest) | CRC-16 over count + payload].
 *     Packet 0's CRC also covers N. Timing comes only from the start edge; packets follow back to back.
 * Serial: "1:OOK", "2:ASK", "3:BFSK", "4:MFSK" or "5:BPSK" selects the TX mode; any other line is sent in that mode.
 *     "noise:<0-7>" adds noise to the TX output at a set SNR (0 = off) for error-rate testing.
 * Threads (core 0): serial input -> TX, RX decoder, LED (1 Hz blink idle, solid while sending).
 * Serial: UART0 (GPIO 0/1), 115200 baud.
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <complex.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/spi.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/timer.h"
#include "hardware/irq.h"
#include "pt_cornell_rp2040_v1_4.h"
#include <stdarg.h>
#include "pico/mutex.h"
#include "hardware/clocks.h"
#include "VGA/vga16_graphics_v3.h"


// Pins
#define PIN_CS   5
#define PIN_SCK  6
#define PIN_MOSI 7
#define PIN_LDAC 8
#define ISR_GPIO 2              // high during the TX ISR (scope probe)
#define LED_PIN  25
#define ADC_CHAN 0              // ADC0 = GPIO 26
#define SPI_PORT spi0

// TX
#define FS_TX        50000      // DAC sample rate (Hz)
#define DELAY        (1000000 / FS_TX)
#define ALARM_NUM    0
#define ALARM_IRQ    timer_hardware_alarm_get_irq_num(timer_hw, ALARM_NUM)
#define DAC_CONFIG_A 0x3000     // channel A, 1x gain, active
#define SYM_RATE     100         // symbols/s: 25, 50 or 100 (8-FSK: 3 bits per data symbol)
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

// RX
#define FS_RX     25000         // FS_TX / 2: DAC images at FS_TX ± f alias back onto f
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

static uint16_t ring[RING_LEN] __attribute__((aligned(2 * RING_LEN)));
static int rx_dma;

// RX state shared by protothread_rx (timing, demodulation) and rx_bit (framing)
static int blk = -1;            // blocks since start edge; -1 = waiting for a message
static int nb, mode;            // bits received in this message, mode named by its preamble
static float ref;               // start-symbol amplitude (full-scale level)
static char line[400], syms[128];   // display: bits of the current output line, 8-FSK symbol values (0-7) received meanwhile
static int ln, sn;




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


// ============================ VGA console (core 1) ============================
// Same 640x480 double-buffered VGA library as Lab 3.
// Core 0 publishes console text; core 1 takes a short snapshot then draws it.
// No VGA calls or mutex calls are made from the 50 kHz timer ISR.

#define VGA_COLS       100     // GLCD font: 6 pixels wide, 8 pixels tall
#define VGA_ROWS       24
#define VGA_HISTORY    4
#define VGA_TX_TEXT    (MAX_PKTS * MAX_LEN + 24)
#define VGA_TEXT_X     8
#define VGA_LINE_H     10

typedef struct {
    char console[VGA_ROWS][VGA_COLS + 1];
    int row, col;              // current console line and column
    int console_count;         // number of lines currently in use
    char history[VGA_HISTORY][VGA_TX_TEXT];
    int history_head;          // next history slot to write
    int history_count;
} vga_state_t;

static vga_state_t vga_state = { .console_count = 1 }; // shared by the two cores
static mutex_t vga_mutex;

// Start a new line, overwriting the oldest one if the console is full.
// Called only while holding vga_mutex.
static void vga_newline(void) {
    vga_state.row = (vga_state.row + 1) % VGA_ROWS;
    vga_state.col = 0;
    if (vga_state.console_count < VGA_ROWS) vga_state.console_count++;
    vga_state.console[vga_state.row][0] = '\0';
}
// Append terminal output, including partial lines (e.g. live RX bits).
static void vga_log_text(const char *s) {
    mutex_enter_blocking(&vga_mutex);
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (c == '\r') continue;
        if (c == '\n') {
            vga_newline();
            continue;
        }
        if (vga_state.col == VGA_COLS) vga_newline();
        // Keep the text safe for the GLCD ASCII font.
        if (c < 32 || c > 126) c = '?';
        vga_state.console[vga_state.row][vga_state.col++] = (char)c;
        vga_state.console[vga_state.row][vga_state.col] = '\0';
    }
    mutex_exit(&vga_mutex);
}


// Replacement for printf in the modem threads: same text on terminal and VGA.
// Do not call from an ISR.
static void modem_printf(const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof buf, fmt, args);
    va_end(args);
    printf("%s", buf);
    vga_log_text(buf);
}

// Save the original transmitted text (not individual packets or RX bits).
// The circular history retains the last four messages.
static void vga_save_tx(int mode, const char *msg) {
    mutex_enter_blocking(&vga_mutex);
    snprintf(vga_state.history[vga_state.history_head], VGA_TX_TEXT,
             "[%s] %s", mode_name[mode], msg);
    vga_state.history_head = (vga_state.history_head + 1) % VGA_HISTORY;
    if (vga_state.history_count < VGA_HISTORY) vga_state.history_count++;
    mutex_exit(&vga_mutex);
}

// Draw a message on up to three lines, with no text off-screen.
static void vga_draw_wrapped(int y, const char *s, char color) {
    char line[VGA_COLS + 1];
    for (int r = 0; r < 3 && *s; r++) {
        int n = 0;
        while (n < VGA_COLS && *s) {
            unsigned char c = (unsigned char)*s++;
            line[n++] = (c >= 32 && c <= 126) ? (char)c : '?';
        }
        line[n] = '\0';
        drawTextGLCD(VGA_TEXT_X, y + r * VGA_LINE_H, line, color, BLACK);
    }
}

// Core 1 owns the graphics routines, as in Lab 3.
static void vga_draw_screen(void) {
    static vga_state_t snapshot;  // avoid placing a large object on core 1's stack

    // Copy under the mutex, release BEFORE drawing.
    mutex_enter_blocking(&vga_mutex);
    snapshot = vga_state;
    mutex_exit(&vga_mutex);

    clearLowFrame(0, BLACK);
    drawTextVGA437(VGA_TEXT_X, 4, "ACOUSTIC MODEM", WHITE, BLACK);
    drawTextGLCD(VGA_TEXT_X, 26, "TERMINAL OUTPUT", GREEN, BLACK);

    // Oldest to newest; scroll up only when the console becomes full.
    for (int i = 0; i < snapshot.console_count; i++) {
        int idx = (snapshot.row + VGA_ROWS + 1 - snapshot.console_count + i) % VGA_ROWS;
        if (snapshot.console[idx][0])
            drawTextGLCD(VGA_TEXT_X, 38 + i * VGA_LINE_H,
                         snapshot.console[idx], WHITE, BLACK);
    }

    drawHLine(0, 284, 640, GREEN);
    drawTextGLCD(VGA_TEXT_X, 294, "TX HISTORY (newest first)", GREEN, BLACK);

    if (snapshot.history_count == 0)
        drawTextGLCD(VGA_TEXT_X, 310, "(No messages sent yet)", WHITE, BLACK);

    for (int i = 0; i < snapshot.history_count; i++) {
        int idx = (snapshot.history_head + VGA_HISTORY - 1 - i) % VGA_HISTORY;
        vga_draw_wrapped(310 + 40 * i, snapshot.history[idx], WHITE);
    }
}

static PT_THREAD(protothread_draw(struct pt *pt)) {
    PT_BEGIN(pt);
    while (1) {
        PT_YIELD_UNTIL(pt, draw_start_signal());
        vga_draw_screen();
    }
    PT_END(pt);
}

static void core1_entry(void) {
    pt_add_thread(protothread_draw);
    pt_schedule_start;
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


// Display: prints the 8-FSK symbol values (if any), then the finished bits line below them
static void rx_line(void) {
    if (sn) modem_printf("RX symbols: %.*s\n", sn, syms);
    modem_printf("%.*s\n", ln, line);
    ln = sn = 0;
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
        vga_log_text("TX> ");
        serial_write;
        serial_read;
        pt_serial_in_buffer[pt_buffer_size - 1] = 0;   // 255 chars without Enter leave no terminator
        static int len, n, npk;
        len = strlen(pt_serial_in_buffer);
        // Mirror the completed input line without echoing it twice on UART.
        vga_log_text(pt_serial_in_buffer);
        vga_log_text("\n");
        if (len == 0) continue;

        // Step: Mode command: "1:OOK" ... "5:BPSK" (any case, "2: ASK" and "3::BFSK" also work) sets the TX mode; anything else is a message
        int m;
        char name[8], extra;
        if (sscanf(pt_serial_in_buffer, "%d %*[:]%7s %c", &m, name, &extra) == 2 &&
            m >= OOK && m <= BPSK && !strcasecmp(name, mode_name[m])) {
            tx_mode = m;
            modem_printf("Mode: %s\n", mode_name[m]);
            continue;
        }

        // Step: Noise command: "noise:<0-7>" (any case) sets the TX noise level; signal peak + noise peak (4a) always fit the DAC
        if (!strncasecmp(pt_serial_in_buffer, "noise", 5) && sscanf(pt_serial_in_buffer + 5, " %*[:]%d %c", &m, &extra) == 1) {
            if (m < 0 || m > 7) {
                modem_printf("Noise levels: 0 (off) to 7\n");
                continue;
            }
            float r = m ? 1.0f / sqrtf(2.0f * powf(10.0f, noise_snr_db[m] / 10.0f)) : 0.0f;   // noise rms / signal peak
            float A = (AMP_MAX - 2) / (1.0f + 2.0f * sqrtf(3.0f) * r);                        // signal peak, leaves room for 4a
            noise_level = m;
            tx_gain = m ? (int)(32768.0f * A / AMP_MAX) : 32768;
            tx_noise_a = (int)(0.866f * r * A);                                                 // a = rms * sqrt(3) / 2
            if (m) modem_printf("Noise: level %d = %d dB SNR (signal peak %d, noise rms %d DAC codes)\n", m, noise_snr_db[m], tx_gain * AMP_MAX >> 15, (int)(1.1547f * tx_noise_a));
            else modem_printf("Noise: off\n");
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

        vga_save_tx(tx_mode, pt_serial_in_buffer);
        // Step: Hand-off to the ISR: sets tx_busy, so the ISR will start sending the symbols.
        tx_nsyms = n;
        tx_idx = 0;
        tx_left = TX_SPS;
        tx_busy = true;
        modem_printf("TX [%s, noise %d]: %d bytes, %d packets, %d total bits, %d symbols, %.2f s\n", mode_name[tx_mode], noise_level, len, npk, n, nsym, (float)nsym / SYM_RATE);
        PT_YIELD_UNTIL(pt, !tx_busy);
        PT_YIELD_usec(20000);   // silent gap so the next start symbol is a rising edge
    }
    PT_END(pt);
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
            modem_printf("RX: unknown preamble\n");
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
            modem_printf("RX: bad header\n");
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
                modem_printf("RX [%s]: \"%s\" (%d/%d packets OK, tone %.0f threshold)\n", mode_name[mode], msg, nok, npk, ref);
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
        gpio_put(LED_PIN, tx_busy || (time_us_32() / 500000) % 2);
        PT_YIELD_usec(10000);
    }
    PT_END(pt);
}

int main(void) {
    set_sys_clock_khz(150000, true); // Match Lab 3's clock configuration for VGA 

    stdio_init_all();

    initVGA();                     // Initialize VGA before claiming the audio RX DMA channel.
    mutex_init(&vga_mutex);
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
    rx_init();

    hw_set_bits(&timer_hw->inte, 1u << ALARM_NUM);
    irq_set_exclusive_handler(ALARM_IRQ, alarm_irq);
    irq_set_enabled(ALARM_IRQ, true);
    alarm_target = timer_hw->timerawl + DELAY;
    timer_hw->alarm[ALARM_NUM] = alarm_target;


    multicore_launch_core1(core1_entry);
    modem_printf("\nModem loopback: %d symbols/s; mode lines 1:OOK 2:ASK 3:BFSK 4:MFSK 5:BPSK (default OOK); noise:0-7 (default 0)\n", SYM_RATE);
    pt_add_thread(protothread_led);
    pt_add_thread(protothread_serial);
    pt_add_thread(protothread_rx);
    pt_schedule_start;
}

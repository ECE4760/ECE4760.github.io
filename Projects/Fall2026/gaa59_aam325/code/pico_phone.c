// pico_phone.c: full-duplex WiFi speakerphone.
// Core 0 handles WiFi and DMA; Core 1 handles AEC.
// GPIO5 pulled high selects access point mode.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/cyw43_arch.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/spi.h"
#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "lwip/netif.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "tusb.h"
#include "dhcpserver.h"
#include "i2s_in.pio.h"
#include "aec.h"

#define USB_STREAM 2 // binary telemetry records
#define GAIN_SHIFT 2

#define AEC_REF_OFFSET_SAMPLES 0
#define REF_JITTER_TOL_SAMPLES 8 // +/-500 us at 16 kHz

#define WIFI_SSID "picow_audio"
#define WIFI_PASS "password123"
#define AP_ADDR   "192.168.4.1"
#define UDP_PORT  5004
#define PIN_ROLE  5

#define PIN_AEC_BTN     11
#define BTN_DEBOUNCE_US 25000u

#define PIN_WS  26
#define PIN_SCK 27
#define PIN_SD  28
_Static_assert(PIN_SCK == PIN_WS + 1,
               "PIN_SCK must equal PIN_WS + 1 for PIO side-set");

#define PIN_DAC_CS  1
#define PIN_DAC_SCK 2
#define PIN_DAC_TX  3
#define SPI_PORT    spi0

#define FRAME_SAMPLES   128
#define FS_HZ           16000
#define SKIP_FRAMES     50
#define RING_FRAMES     16
#define PREFILL         6
#define RXQ             16
#define REF_HIST_BLOCKS 8

#define DAC_CFG_A       0x3000
#define DAC_MID         (DAC_CFG_A | 2048)
#define LINK_TIMEOUT_US 3000000
#define PKT_BYTES       (sizeof(uint16_t) + FRAME_SAMPLES * sizeof(int16_t))

// Single-slot handoff between Core 0 and Core 1.
enum { AEC_IDLE = 0, AEC_BUSY = 1, AEC_DONE = 2 };

static struct {
    int16_t far_ref[FRAME_SAMPLES];
    int16_t near[FRAME_SAMPLES];
    int16_t out[FRAME_SAMPLES];
    uint16_t seq;
    bool aec_on;
    bool ref_valid;
    bool discontinuous;
    uint32_t aec_us;
    uint32_t fallback_frames;
    uint32_t history_resets;
    uint32_t promotions;
    uint32_t train, hold, trip, capture;
    float gain;
} aec_job;

extern uint32_t bench_train, bench_hold, bench_trip;
extern float bench_gain;
static volatile uint8_t aec_state = AEC_IDLE;

static void __not_in_flash_func(core1_entry)(void) {
    aec_init();

    while (true) {
        multicore_fifo_pop_blocking();
        __dmb();

        uint32_t t0 = time_us_32();
        bench_train = bench_hold = bench_trip = 0;
        bench_gain = 1.0f;

        if (!aec_job.ref_valid) {
            aec_reset_history();
            memcpy(aec_job.out, aec_job.near, sizeof(aec_job.out));
        } else {
            if (aec_job.discontinuous) {
                aec_reset_history();
            }
            aec_process(aec_job.far_ref, aec_job.near,
                        aec_job.out, FRAME_SAMPLES);
        }
        aec_job.aec_us = time_us_32() - t0;

        aec_job.train = bench_train;
        aec_job.hold = bench_hold;
        aec_job.trip = bench_trip;
        aec_job.gain = bench_gain;
        aec_get_counts(&aec_job.fallback_frames, &aec_job.history_resets,
                       &aec_job.promotions);
        __dmb();
        aec_state = AEC_DONE;
    }
}

static volatile uint32_t peer_ip = 0, last_rx_us = 0;
static volatile uint32_t rx_data = 0, lost = 0;
static volatile bool have_prev = false;
static uint16_t prev_seq;
static dhcp_server_t dhcp;
static bool is_ap;

// Button toggles whether processed or raw mic audio is transmitted.
static bool aec_enabled = true;
static bool btn_stable = false;
static bool btn_raw = false;
static uint32_t btn_change_us = 0;

static void set_aec_led(bool on) {
    cyw43_arch_lwip_begin();
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on ? 1 : 0);
    cyw43_arch_lwip_end();
}

static void btn_led_init(void) {
    gpio_init(PIN_AEC_BTN);
    gpio_set_dir(PIN_AEC_BTN, GPIO_IN);
    gpio_pull_up(PIN_AEC_BTN);
    set_aec_led(aec_enabled);

    busy_wait_us(100);
    bool pressed = !gpio_get(PIN_AEC_BTN);
    btn_stable = pressed;
    btn_raw = pressed;
    btn_change_us = time_us_32();
}

static void btn_poll(uint32_t now_us) {
    bool pressed = !gpio_get(PIN_AEC_BTN);
    if (pressed != btn_raw) {
        btn_raw = pressed;
        btn_change_us = now_us;
    } else if (pressed != btn_stable &&
               (uint32_t)(now_us - btn_change_us) >= BTN_DEBOUNCE_US) {
        btn_stable = pressed;
        if (btn_stable) {
            aec_enabled = !aec_enabled;
            set_aec_led(aec_enabled);
        }
    }
}

// I2S microphone capture with two chained DMA channels.
static PIO pio;
static uint sm;
static int32_t mic_buf[2][FRAME_SAMPLES];
static int mch[2];
static volatile uint32_t mic_frames = 0;
static volatile uint32_t mic_last_end_us = 0;
static volatile uint32_t mic_meta_seq = 0;

// 150 Hz 2nd-order Butterworth high-pass at 16 kHz.
_Static_assert(FS_HZ == 16000, "Recalculate mic HPF coefficients for this rate");

static float mic_hp_z1;
static float mic_hp_z2;

static inline int16_t mic_highpass(int32_t pcm) {
    float x = (float)pcm;
    float y = 0.95920315f * x + mic_hp_z1;

    mic_hp_z1 = -1.91840630f * x + 1.91674122f * y + mic_hp_z2;
    mic_hp_z2 =  0.95920315f * x - 0.92007138f * y;

    if (y >= 32767.0f) return 32767;
    if (y <= -32768.0f) return -32768;
    return (int16_t)(y >= 0.0f ? y + 0.5f : y - 0.5f);
}

static void mic_isr(void) {
    uint32_t now_us = time_us_32();
    for (int i = 0; i < 2; i++) {
        if (dma_channel_get_irq0_status(mch[i])) {
            dma_channel_acknowledge_irq0(mch[i]);
            dma_channel_set_write_addr(mch[i], mic_buf[i], false);

            mic_meta_seq++;
            __dmb();
            mic_frames++;
            mic_last_end_us = now_us;
            __dmb();
            mic_meta_seq++;
        }
    }
}

static void mic_init(void) {
    float div = (float)clock_get_hz(clk_sys) / (FS_HZ * 128.0f);
    uint off;
    bool ok = pio_claim_free_sm_and_add_program(&i2s_in_program,
                                                &pio, &sm, &off);
    hard_assert(ok);

    pio_sm_config c = i2s_in_program_get_default_config(off);
    sm_config_set_in_pins(&c, PIN_SD);
    sm_config_set_sideset_pins(&c, PIN_WS);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&c, div);

    pio_gpio_init(pio, PIN_SD);
    pio_gpio_init(pio, PIN_WS);
    pio_gpio_init(pio, PIN_SCK);
    pio_sm_set_consecutive_pindirs(pio, sm, PIN_SD, 1, false);
    pio_sm_set_consecutive_pindirs(pio, sm, PIN_WS, 2, true);
    pio_sm_init(pio, sm, off, &c);

    mch[0] = dma_claim_unused_channel(true);
    mch[1] = dma_claim_unused_channel(true);
    for (int i = 0; i < 2; i++) {
        dma_channel_config d = dma_channel_get_default_config(mch[i]);
        channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
        channel_config_set_read_increment(&d, false);
        channel_config_set_write_increment(&d, true);
        channel_config_set_dreq(&d, pio_get_dreq(pio, sm, false));
        channel_config_set_chain_to(&d, mch[1 - i]);
        dma_channel_configure(mch[i], &d, mic_buf[i], &pio->rxf[sm],
                              FRAME_SAMPLES, false);
        dma_channel_set_irq0_enabled(mch[i], true);
    }

    irq_add_shared_handler(DMA_IRQ_0, mic_isr,
                           PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_channel_start(mch[0]);
    pio_sm_set_enabled(pio, sm, true);
}

// Playback queues and DAC reference history.
static int16_t rxq[RXQ][FRAME_SAMPLES];
static uint8_t rxq_gap[RXQ];
static volatile uint32_t rxq_wr = 0, rxq_rd = 0;

static uint16_t ring[RING_FRAMES][FRAME_SAMPLES];
static volatile uint32_t ring_wr = 0, ring_rd = 0;
static volatile bool buffering = true;
static uint16_t dac_buf[2][FRAME_SAMPLES];
static uint32_t dac_buf_block[2];
static int dch[2];

static int16_t ref_hist[REF_HIST_BLOCKS][FRAME_SAMPLES];
static volatile uint32_t dac_filled_blocks = 0;
static volatile uint32_t dac_done_block = 0;
static volatile uint32_t dac_done_us = 0;
static volatile bool dac_has_done = false;
static volatile uint32_t dac_meta_seq = 0;

// Telemetry counters (snapshotted on Core 0 with IRQs masked).
static volatile uint32_t rx_over, ring_over, underruns, silent, inserted;
static volatile uint32_t repeat, late, seq_jump, arrival_over, arrival_count;
static volatile uint32_t arrivals[64];
static uint32_t sent, send_errors, timeouts, rediscoveries, usb_skip, jobs, overdue;
static uint32_t last_stats, last_rssi, poll_us, poll_id;
static int32_t rssi;
static bool ever_connected;

static inline int16_t dac_word_to_ref_pcm(uint16_t w) {
    int32_t code12 = (int32_t)(w & 0x0FFFu) - 2048;
    return (int16_t)(code12 * 16);
}

static void ring_push_frame(const int16_t *s) {
    if (ring_wr - ring_rd >= RING_FRAMES) {
        ring_over++;
        return;
    }
    if (!s) inserted++;

    uint32_t idx = ring_wr % RING_FRAMES;
    for (int i = 0; i < FRAME_SAMPLES; i++) {
        if (s) {
            int32_t v = ((int32_t)s[i] * (1 << GAIN_SHIFT)) >> 4;
            if (v > 2047) v = 2047;
            if (v < -2048) v = -2048;
            ring[idx][i] = DAC_CFG_A | (uint16_t)(v + 2048);
        } else {
            ring[idx][i] = DAC_MID;
        }
    }
    __dmb();
    ring_wr++;
}

static void dac_fill_block(int buf_idx) {
    uint16_t *dst = dac_buf[buf_idx];
    uint32_t b = dac_filled_blocks;
    int16_t *ref_dst = ref_hist[b % REF_HIST_BLOCKS];

    uint32_t fill = ring_wr - ring_rd;
    if (buffering && fill >= PREFILL) buffering = false;

    if (!buffering && fill > 0) {
        uint32_t idx = ring_rd % RING_FRAMES;
        for (int i = 0; i < FRAME_SAMPLES; i++) {
            uint16_t w = ring[idx][i];
            dst[i] = w;
            ref_dst[i] = dac_word_to_ref_pcm(w);
        }
        __dmb();
        ring_rd++;
    } else {
        for (int i = 0; i < FRAME_SAMPLES; i++) {
            dst[i] = DAC_MID;
            ref_dst[i] = 0;
        }
        if (!buffering) underruns++;
        silent++;
        buffering = true;
    }

    dac_buf_block[buf_idx] = b;
    dac_filled_blocks = b + 1;
}

static void dac_isr(void) {
    uint32_t now_us = time_us_32();
    for (int i = 0; i < 2; i++) {
        if (dma_channel_get_irq1_status(dch[i])) {
            dma_channel_acknowledge_irq1(dch[i]);
            dma_channel_set_read_addr(dch[i], dac_buf[i], false);

            dac_meta_seq++;
            __dmb();
            dac_done_block = dac_buf_block[i];
            dac_done_us = now_us;
            dac_has_done = true;
            dac_fill_block(i);
            __dmb();
            dac_meta_seq++;
        }
    }
}

static void dac_init(void) {
    uint32_t sys = clock_get_hz(clk_sys);
    spi_init(SPI_PORT, 10 * 1000 * 1000);
    spi_set_format(SPI_PORT, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_DAC_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_DAC_TX, GPIO_FUNC_SPI);
    gpio_set_function(PIN_DAC_CS, GPIO_FUNC_SPI);

    int timer = dma_claim_unused_timer(true);
    dma_timer_set_fraction(timer, 2, sys / (FS_HZ / 2));

    dch[0] = dma_claim_unused_channel(true);
    dch[1] = dma_claim_unused_channel(true);
    for (int i = 0; i < 2; i++) {
        dma_channel_config d = dma_channel_get_default_config(dch[i]);
        channel_config_set_transfer_data_size(&d, DMA_SIZE_16);
        channel_config_set_read_increment(&d, true);
        channel_config_set_write_increment(&d, false);
        channel_config_set_dreq(&d, dma_get_timer_dreq(timer));
        channel_config_set_chain_to(&d, dch[1 - i]);
        dma_channel_configure(dch[i], &d, &spi_get_hw(SPI_PORT)->dr,
                              dac_buf[i], FRAME_SAMPLES, false);
        dma_channel_set_irq1_enabled(dch[i], true);
    }

    irq_add_shared_handler(DMA_IRQ_1, dac_isr,
                           PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_enabled(DMA_IRQ_1, true);

    dac_fill_block(0);
    dac_fill_block(1);
    dma_channel_start(dch[0]);
}

// Reconstruct the 128-sample DAC reference window aligned to a mic frame.
static bool ref_locked = false;
static int64_t ref_expected_start = 0;

static bool ref_snapshot_build(uint32_t mic_end_us, bool force_reanchor,
                               int16_t *dst, bool *out_resynced) {
    *out_resynced = false;
    for (int attempt = 0; attempt < 3; attempt++) {
        uint32_t s1 = dac_meta_seq;
        __dmb();
        if (s1 & 1u) continue;

        bool has_done = dac_has_done;
        uint32_t done_blk = dac_done_block;
        uint32_t done_us = dac_done_us;
        uint32_t filled_blk = dac_filled_blocks;
        __dmb();
        if (dac_meta_seq != s1) continue;
        if (!has_done) return false;

        int32_t dt_us = (int32_t)(mic_end_us - done_us);
        int32_t delta_s = (dt_us >= 0) ? ((2 * dt_us + 62) / 125)
                                       : ((2 * dt_us - 62) / 125);
        int64_t dac_end_sample = (int64_t)(done_blk + 1u) * FRAME_SAMPLES;
        int64_t measured_start = dac_end_sample + (int64_t)delta_s
                               - FRAME_SAMPLES - AEC_REF_OFFSET_SAMPLES;

        int64_t start_sample;
        bool did_resync = false;
        if (!ref_locked || force_reanchor) {
            start_sample = measured_start;
            did_resync = true;
        } else {
            int64_t err = measured_start - ref_expected_start;
            if (err >= -REF_JITTER_TOL_SAMPLES && err <= REF_JITTER_TOL_SAMPLES) {
                start_sample = ref_expected_start;
            } else {
                start_sample = measured_start;
                did_resync = true;
            }
        }

        int64_t max_valid = (int64_t)filled_blk * FRAME_SAMPLES;
        int64_t min_valid = (filled_blk > (REF_HIST_BLOCKS - 1u))
                          ? (int64_t)(filled_blk - (REF_HIST_BLOCKS - 1u)) * FRAME_SAMPLES
                          : 0;
        if (start_sample < min_valid || start_sample + FRAME_SAMPLES > max_valid) {
            return false;
        }

        uint32_t blk0 = (uint32_t)(start_sample / FRAME_SAMPLES);
        uint32_t off0 = (uint32_t)(start_sample % FRAME_SAMPLES);
        uint32_t first_n = FRAME_SAMPLES - off0;
        memcpy(dst, &ref_hist[blk0 % REF_HIST_BLOCKS][off0],
               first_n * sizeof(int16_t));
        if (first_n < FRAME_SAMPLES) {
            uint32_t blk1 = blk0 + 1u;
            memcpy(dst + first_n, ref_hist[blk1 % REF_HIST_BLOCKS],
                   (FRAME_SAMPLES - first_n) * sizeof(int16_t));
        }

        __dmb();
        if (dac_meta_seq == s1) {
            ref_locked = true;
            ref_expected_start = start_sample + FRAME_SAMPLES;
            *out_resynced = did_resync;
            return true;
        }
    }
    return false;
}

static void recv_cb(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                    const ip_addr_t *addr, u16_t port) {
    uint32_t sender = ip4_addr_get_u32(ip_2_ip4(addr));
    uint32_t me = ip4_addr_get_u32(netif_ip4_addr(netif_default));

    if (sender != me) {
        if (!peer_ip && ever_connected) rediscoveries++;
        ever_connected = true;
        peer_ip = sender;
        last_rx_us = time_us_32();

        if (p->tot_len == PKT_BYTES) {
            if (arrival_count < 64) {
                arrivals[arrival_count++] = last_rx_us;
            } else {
                arrival_over++;
            }

            uint16_t seq;
            pbuf_copy_partial(p, &seq, sizeof(seq), 0);
            bool play = true;
            uint8_t fill = 0;

            if (have_prev) {
                int16_t gap = (int16_t)(seq - (uint16_t)(prev_seq + 1));
                if (gap > 0 && gap < 1000) {
                    lost += gap;
                    fill = gap > 3 ? 3 : gap;
                } else if (gap < 0 && gap > -1000) {
                    if (seq == prev_seq) {
                        repeat++;
                    } else {
                        late++;
                    }
                    play = false;
                } else if (gap != 0) {
                    seq_jump++;
                }
            }

            if (play) {
                rx_data++;
                prev_seq = seq;
                have_prev = true;
                if (rxq_wr - rxq_rd < RXQ) {
                    uint32_t slot = rxq_wr % RXQ;
                    pbuf_copy_partial(p, rxq[slot], sizeof(rxq[slot]),
                                      sizeof(seq));
                    rxq_gap[slot] = fill;
                    __dmb();
                    rxq_wr++;
                } else {
                    rx_over++;
                }
            }
        }
    }
    pbuf_free(p);
}

static void station_join(void) {
    while (cyw43_arch_wifi_connect_timeout_ms(WIFI_SSID, WIFI_PASS,
                                              CYW43_AUTH_WPA2_AES_PSK, 10000)) {
        printf("WiFi connect failed, retrying...\n");
    }
}

typedef struct {
    uint32_t magic, capture, elapsed, enabled, valid, reset, train, hold, trip;
    float gain;
    uint32_t fallback, resets, promotions, ring;
    int16_t audio[3][FRAME_SAMPLES];
    uint32_t end;
} audio_record;

typedef struct {
    uint32_t magic, us, ap, connected, gain, prefill, capacity, rssi_id;
    int32_t dbm;
    uint32_t poll_us, mic, dac, rx, lost, sent, send_errors, missed, drops;
    uint32_t invalid, resync, rx_over, ring_over, underruns, silent, inserted;
    uint32_t repeat, late, jumps, timeouts, rediscoveries, skipped, jobs, overdue;
    uint32_t arrival_over, count, arrival[64], end;
} status_record;

_Static_assert(sizeof(audio_record) == 828 && sizeof(status_record) == 400,
               "Update benchmark.py for new record layout");
_Static_assert(CFG_TUD_CDC_TX_BUFSIZE >= sizeof(audio_record),
               "CDC TX buffer too small");

static void report_status(uint32_t missed, uint32_t drops,
                          uint32_t invalid, uint32_t resync) {
    uint32_t now = time_us_32();
    if (now - last_stats < 200000u || !tud_cdc_connected()) return;

    // RSSI polling disabled by default to avoid long-range stalls.
    if (false && !is_ap && now - last_rssi >= 1000000u) {
        last_rssi = now;
        int32_t value = 0;
        cyw43_arch_lwip_begin();
        int rc = cyw43_wifi_get_rssi(&cyw43_state, &value);
        cyw43_arch_lwip_end();
        poll_us = time_us_32() - now;
        rssi = rc == 0 ? value : 0;
        poll_id++;
    }

    if (tud_cdc_write_available() < sizeof(status_record)) return;

    uint32_t irq = save_and_disable_interrupts();
    last_stats = time_us_32();
    status_record record = {
        0x31545350, last_stats, is_ap, peer_ip != 0, GAIN_SHIFT, PREFILL,
        RING_FRAMES, poll_id, rssi, poll_us, mic_frames, dac_filled_blocks - 2,
        rx_data, lost, sent, send_errors, missed, drops, invalid, resync,
        rx_over, ring_over, underruns, silent, inserted, repeat, late, seq_jump,
        timeouts, rediscoveries, usb_skip, jobs, overdue, arrival_over,
        arrival_count, {0}, 0x21444e45
    };
    for (unsigned i = 0; i < arrival_count; i++) {
        record.arrival[i] = arrivals[i];
    }
    arrival_count = 0;
    restore_interrupts(irq);

    tud_cdc_write(&record, sizeof(record));
    tud_cdc_write_flush();
}

int main(void) {
    stdio_init_all();
    gpio_init(PIN_ROLE);
    gpio_set_dir(PIN_ROLE, GPIO_IN);
    gpio_pull_down(PIN_ROLE);
    sleep_ms(3000);

    is_ap = gpio_get(PIN_ROLE);
    printf("CFG role=%s gain=%d usb_stream=%d ref_off=%d\n",
           is_ap ? "AP" : "STA", GAIN_SHIFT, USB_STREAM, AEC_REF_OFFSET_SAMPLES);
    if (cyw43_arch_init()) return 1;

    if (is_ap) {
        cyw43_wifi_ap_set_channel(&cyw43_state, 11);
        cyw43_arch_enable_ap_mode(WIFI_SSID, WIFI_PASS, CYW43_AUTH_WPA2_AES_PSK);
        ip4_addr_t gw, mask;
        ipaddr_aton(AP_ADDR, &gw);
        IP4_ADDR(&mask, 255, 255, 255, 0);
        dhcp_server_init(&dhcp, &gw, &mask);
    } else {
        cyw43_arch_enable_sta_mode();
        station_join();
    }

    cyw43_wifi_pm(&cyw43_state,
                  cyw43_pm_value(CYW43_NO_POWERSAVE_MODE, 20, 1, 1, 1));

    cyw43_arch_lwip_begin();
    struct udp_pcb *pcb = udp_new();
    udp_bind(pcb, IP_ANY_TYPE, UDP_PORT);
    udp_recv(pcb, recv_cb, NULL);
    cyw43_arch_lwip_end();

    multicore_launch_core1(core1_entry);
    btn_led_init();
    mic_init();
    dac_init();

    uint32_t last_hello = 0;
    uint32_t seen = 0, mic_missed = 0, aec_drop = 0, ref_bad = 0, ref_resync = 0;
    bool pending_discont = true;

    while (true) {
        uint32_t now_us = time_us_32();
        btn_poll(now_us);
        report_status(mic_missed, aec_drop, ref_bad, ref_resync);
        now_us = time_us_32();

        if (peer_ip != 0 && (int32_t)(now_us - last_rx_us) > LINK_TIMEOUT_US) {
            timeouts++;
            cyw43_arch_lwip_begin();
            peer_ip = 0;
            have_prev = false;
            rxq_rd = rxq_wr;
            cyw43_arch_lwip_end();
            pending_discont = true;

            if (!is_ap && cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA)
                          != CYW43_LINK_UP) {
                station_join();
            }
            continue;
        }

        if (peer_ip == 0 && now_us - last_hello >= 1000000u) {
            last_hello = now_us;
            cyw43_arch_lwip_begin();
            struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, 5, PBUF_RAM);
            if (p) {
                memcpy(p->payload, "hello", 5);
                udp_sendto(pcb, p, IP_ADDR_BROADCAST, UDP_PORT);
                pbuf_free(p);
            }
            cyw43_arch_lwip_end();
        }

        // Drain received UDP frames into the DAC playback ring.
        while (rxq_rd != rxq_wr) {
            uint32_t slot = rxq_rd % RXQ;
            for (int k = 0; k < rxq_gap[slot]; k++) {
                ring_push_frame(NULL);
            }
            ring_push_frame(rxq[slot]);
            __dmb();
            rxq_rd++;
        }

        // Retire completed AEC job and transmit UDP frame.
        if (aec_state == AEC_DONE) {
            __dmb();
            const int16_t *tx_pcm = aec_job.aec_on ? aec_job.out : aec_job.near;

            if (peer_ip != 0) {
                uint8_t pkt[PKT_BYTES];
                memcpy(pkt, &aec_job.seq, sizeof(aec_job.seq));
                memcpy(pkt + sizeof(aec_job.seq), tx_pcm,
                       FRAME_SAMPLES * sizeof(int16_t));

                ip_addr_t dst;
                ip_addr_set_ip4_u32(&dst, peer_ip);
                cyw43_arch_lwip_begin();
                struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, PKT_BYTES, PBUF_RAM);
                if (p) {
                    memcpy(p->payload, pkt, PKT_BYTES);
                    if (udp_sendto(pcb, p, &dst, UDP_PORT) == ERR_OK) {
                        sent++;
                    } else {
                        send_errors++;
                    }
                    pbuf_free(p);
                } else {
                    send_errors++;
                }
                cyw43_arch_lwip_end();
            }

            jobs++;
            if (aec_job.aec_us >= 8000) overdue++;

            if (tud_cdc_connected() &&
                tud_cdc_write_available() >= sizeof(audio_record)) {
                static audio_record frame;
                frame.magic = 0x31464150;
                frame.capture = aec_job.capture;
                frame.elapsed = aec_job.aec_us;
                frame.enabled = aec_job.aec_on;
                frame.valid = aec_job.ref_valid;
                frame.reset = aec_job.discontinuous;
                frame.train = aec_job.train;
                frame.hold = aec_job.hold;
                frame.trip = aec_job.trip;
                frame.gain = aec_job.gain;
                frame.fallback = aec_job.fallback_frames;
                frame.resets = aec_job.history_resets;
                frame.promotions = aec_job.promotions;
                frame.ring = ring_wr - ring_rd;
                memcpy(frame.audio[0], aec_job.far_ref, sizeof(frame.audio[0]));
                memcpy(frame.audio[1], aec_job.near, sizeof(frame.audio[1]));
                memcpy(frame.audio[2], tx_pcm, sizeof(frame.audio[2]));
                frame.end = 0x21444e45;
                if (tud_cdc_write(&frame, sizeof(frame)) != sizeof(frame)) {
                    usb_skip++;
                }
                tud_cdc_write_flush();
            } else {
                usb_skip++;
            }

            __dmb();
            aec_state = AEC_IDLE;
        }

        // Snapshot mic frame index and completion timestamp without masking IRQs.
        uint32_t n = 0, mic_end_us = 0;
        bool have_mic = false;
        for (int tries = 0; tries < 3; tries++) {
            uint32_t m1 = mic_meta_seq;
            __dmb();
            if (m1 & 1u) continue;

            n = mic_frames;
            mic_end_us = mic_last_end_us;
            __dmb();
            if (mic_meta_seq == m1) {
                have_mic = true;
                break;
            }
        }

        if (have_mic && n != seen) {
            if (seen != 0 && (n - seen) > 1u) {
                mic_missed += (n - seen) - 1u;
                pending_discont = true;
            }

            const int32_t *b = mic_buf[(n - 1u) & 1u];
            seen = n;

            if (seen > SKIP_FRAMES && peer_ip != 0) {
                if (aec_state != AEC_IDLE) {
                    aec_drop++;
                    pending_discont = true;
                } else {
                    for (int i = 0; i < FRAME_SAMPLES; i++) {
                        int32_t s24 = ((int32_t)((uint32_t)b[i] << 1)) >> 8;
                        int32_t v = mic_highpass(s24 >> 8);
                        aec_job.near[i] = (int16_t)v;
                    }

                    if ((uint32_t)(mic_frames - n) >= 2u) {
                        mic_missed++;
                        pending_discont = true;
                    }

                    bool resynced = false;
                    bool ref_ok = ref_snapshot_build(mic_end_us, pending_discont,
                                                     aec_job.far_ref, &resynced);
                    if (!ref_ok) {
                        memset(aec_job.far_ref, 0, sizeof(aec_job.far_ref));
                        ref_bad++;
                        ref_locked = false;
                        pending_discont = true;
                    } else if (resynced) {
                        ref_resync++;
                    }

                    aec_job.capture = n;
                    aec_job.seq = (uint16_t)n;
                    aec_job.aec_on = aec_enabled;
                    aec_job.ref_valid = ref_ok;
                    aec_job.discontinuous = pending_discont || resynced;
                    if (ref_ok) pending_discont = false;

                    __dmb();
                    aec_state = AEC_BUSY;
                    if (!multicore_fifo_push_timeout_us(1, 0)) {
                        aec_state = AEC_IDLE;
                        aec_drop++;
                        pending_discont = true;
                    }
                }
            } else {
                pending_discont = true;
            }
        }
    }
}
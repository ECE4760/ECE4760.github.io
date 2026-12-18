/*
Pico flight tracker

Receives aircraft frames over WiFi and coordinates tracking controls VGA and audio
*/

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/sync.h"
#include "pico/cyw43_arch.h"
#include "hardware/clocks.h"
#include "hardware/adc.h"
#include "lwip/udp.h"
#include "dhcpserver.h"
#include "vga16_graphics_v3.h"
#include "adsb_decoder.h"
#include "adsb_map.h"
#include "adsb_controls.h"
#include "adsb_announcer.h"
#include "adsb_voice.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"

// Use Ithaca as the default receiver location unless the build supplies another center
#ifndef ADSB_RECEIVER_LAT
#define ADSB_RECEIVER_LAT 42.4439
#endif
#ifndef ADSB_RECEIVER_LON
#define ADSB_RECEIVER_LON -76.5031
#endif
#ifndef ADSB_RANGE_MI
#define ADSB_RANGE_MI 100.0
#endif

// The host sends one JSON envelope per datagram to this port
#define UDP_PORT 5005
#define RX_CAPACITY 64
#define MAX_DATAGRAM 512
#define AP_SSID "PicoFlightTracker"
#define AP_PASSWORD "flighttracker"

// Rotary encoder pins and volume slider settings
#define ENC_PIN_A 27
#define ENC_PIN_B 28
#define ENC_BUTTON_PIN 0
#define VOLUME_POT_PIN 26
#define VOLUME_POT_ADC_INPUT 0
#define VOLUME_POT_INTERVAL_MS 20u

typedef struct {
    char data[MAX_DATAGRAM];
    uint16_t size;
    uint64_t arrival_ms, source_id;
} received_packet_t;

// The callback writes at the head and the main loop reads at the tail
// The difference between the counters gives the number of queued packets
static received_packet_t rx_queue[RX_CAPACITY];
static unsigned rx_head, rx_tail;
static uint32_t rx_received, rx_dropped;
static uint64_t rx_last_ms;
static critical_section_t rx_lock;
static dhcp_server_t dhcp;
static adsb_tracker_t tracker;
static adsb_announcer_t announcer;
static adsb_map_config_t map = {
    .latitude = ADSB_RECEIVER_LAT, .longitude = ADSB_RECEIVER_LON, .range_mi = ADSB_RANGE_MI
};
static volatile uint8_t encoder_prev_state;
static volatile int8_t encoder_quarter_steps;
// The GPIO interrupt accumulates detents for the main loop
static volatile int32_t encoder_detents;
static adsb_button_t encoder_button;
static adsb_volume_slider_t volume_slider;

// Average eight ADC readings to reduce noise from the volume slider
static uint16_t read_volume_slider(void) {
    adc_select_input(VOLUME_POT_ADC_INPUT);
    unsigned sum = 0;
    for (unsigned i = 0; i < 8; ++i) sum += adc_read();
    return (uint16_t)((sum+4)/8);
}

// The encoder reading is adapted from our second lab
static uint8_t read_encoder_state(void) {
    uint32_t pins = gpio_get_all();
    return (((pins >> ENC_PIN_A) & 1u) << 1) | ((pins >> ENC_PIN_B) & 1u);
}

// Look up the direction of each quadrature transition and discard a jump across two states
static void update_encoder(uint8_t state) {
    static const int8_t transitions[16] = {
         0, -1, 1, 0,
         1, 0, 0, -1,
        -1, 0, 0, 1,
         0, 1, -1, 0
    };
    if ((encoder_prev_state ^ state) == 3u) {
        encoder_quarter_steps = 0;
    } else {
        encoder_quarter_steps += transitions[(encoder_prev_state << 2) | state];
    }
    encoder_prev_state = state;

    // Pass one detent to the main loop after a net movement of four quarter steps
    if (encoder_quarter_steps >= 4) {
        ++encoder_detents;
        encoder_quarter_steps = 0;
    } else if (encoder_quarter_steps <= -4) {
        --encoder_detents;
        encoder_quarter_steps = 0;
    }
}

// Read both encoder pins on either edge of either pin
static void gpio_callback(uint gpio, uint32_t events) {
    (void)events;
    if (gpio == ENC_PIN_A || gpio == ENC_PIN_B) update_encoder(read_encoder_state());
}

// Read and reset the encoder count with interrupts paused so an edge cannot be lost
static int take_encoder_detents(void) {
    uint32_t saved = save_and_disable_interrupts();
    int detents = (int)encoder_detents;
    encoder_detents = 0;
    restore_interrupts(saved);
    return detents;
}

// Copy the packet in the lwIP background callback and leave decoding to the main loop
static void receive_udp(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                        const ip_addr_t *address, u16_t port) {
    (void)arg; (void)pcb;
    if (!p) return;
    uint64_t now = time_us_64()/1000;
    critical_section_enter_blocking(&rx_lock);
    ++rx_received;
    rx_last_ms = now;
    if (p->tot_len == 0 || p->tot_len > MAX_DATAGRAM || rx_head-rx_tail >= RX_CAPACITY) {
        ++rx_dropped;
    } else {
        received_packet_t *slot = &rx_queue[rx_head % RX_CAPACITY];
        // Copy the complete datagram even when lwIP stores it in a chain of buffers
        slot->size = pbuf_copy_partial(p, slot->data, p->tot_len, 0);
        slot->arrival_ms = now;
        // Combine the sender IP address and port so the tracker can detect a new feed
        slot->source_id = ((uint64_t)ip4_addr_get_u32(ip_2_ip4(address)) << 16) | port;
        ++rx_head;
    }
    critical_section_exit(&rx_lock);
    pbuf_free(p);
}

// Take a copy out of the queue before decoding so the callback can reuse the slot
static bool pop_packet(received_packet_t *out) {
    critical_section_enter_blocking(&rx_lock);
    bool available = rx_tail != rx_head;
    if (available) *out = rx_queue[rx_tail++ % RX_CAPACITY];
    critical_section_exit(&rx_lock);
    return available;
}

// Start the local access point and give the host an address through DHCP
static const char *start_network(void) {
    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) return "WIFI INITIALIZATION FAILED";
    cyw43_arch_enable_ap_mode(AP_SSID, AP_PASSWORD, CYW43_AUTH_WPA2_AES_PSK);
    ip4_addr_t gateway, mask;
    gateway.addr = PP_HTONL(CYW43_DEFAULT_IP_AP_ADDRESS);
    mask.addr = PP_HTONL(CYW43_DEFAULT_IP_MASK);
    // Hold the SDK network lock while registering the UDP callback from the main core
    cyw43_arch_lwip_begin();
    dhcp_server_init(&dhcp, &cyw43_state.netif[CYW43_ITF_AP], &gateway, &mask);
    struct udp_pcb *receiver = udp_new_ip_type(IPADDR_TYPE_V4);
    err_t result = receiver ? udp_bind(receiver, IP_ANY_TYPE, UDP_PORT) : ERR_MEM;
    if (result == ERR_OK) udp_recv(receiver, receive_udp, NULL);
    else if (receiver) udp_remove(receiver);
    cyw43_arch_lwip_end();
    if (result != ERR_OK) return "UDP BIND FAILED";
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
    printf("Join %s (password %s); send raw ADS-B JSON to 192.168.4.1:%u\n",
           AP_SSID, AP_PASSWORD, UDP_PORT);
    return NULL;
}

// Print tracker counters and the audio state over USB serial
static void print_status(void) {
    printf("Receiver %.6f %.6f; range %.1f statute mi\n", map.latitude, map.longitude, map.range_mi);
    printf("Past trails %s (60s history)\n",
           map.controls.trajectories_enabled ? "on" : "off");
    printf("Display mode %s\n", map.controls.map_mode ? "map" : "radar");
    printf("UDP %lu, valid %lu, CRC errors %lu, JSON errors %lu, dropped %lu, other %lu, evictions %lu\n",
           (unsigned long)map.received, (unsigned long)tracker.valid_frames,
           (unsigned long)tracker.bad_crc, (unsigned long)tracker.bad_packets,
           (unsigned long)map.dropped, (unsigned long)tracker.unsupported,
           (unsigned long)tracker.evictions);
    adsb_voice_status_t audio = adsb_voice_status();
    printf("Audio %s, %s, volume %u%%, busy %u, queued %u, spoken %lu, cancelled %lu, suppressed %lu, queue retries %lu\n",
           audio.failed ? "FAILED" : audio.ready ? "ready" : "starting",
           audio.enabled ? "on" : "off", audio.volume, audio.busy, audio.queued,
           (unsigned long)audio.spoken, (unsigned long)audio.cancelled,
           (unsigned long)audio.suppressed, (unsigned long)audio.queue_full);
}

// Apply valid serial settings and dispatch audio diagnostic commands
static void serial_command(char *line) {
    double lat, lon, range;
    char trailing;
    unsigned volume;
    if (sscanf(line, "location %lf %lf %c", &lat, &lon, &trailing) == 2 &&
        isfinite(lat) && isfinite(lon) && fabs(lat) <= 90 && fabs(lon) <= 180) {
        map.latitude = lat; map.longitude = lon;
        print_status();
    } else if (sscanf(line, "range %lf %c", &range, &trailing) == 1 &&
               isfinite(range) && range >= 1 && range <= 1000) {
        map.range_mi = range;
        print_status();
    } else if (!strcmp(line, "clear")) {
        adsb_tracker_clear_aircraft(&tracker);
        adsb_voice_cancel();
        printf("Aircraft cleared.\n");
    } else if (!strcmp(line, "audio test")) {
        printf("Audio speech test: %s\n", adsb_voice_test() ? "queued (if enabled)" : "queue full/unavailable");
    } else if (!strcmp(line, "audio tone")) {
        printf("Audio 440 Hz tone: %s\n", adsb_voice_tone() ? "queued (if enabled)" : "queue full/unavailable");
    } else if (!strcmp(line, "audio on") || !strcmp(line, "audio off")) {
        adsb_voice_set_enabled(!strcmp(line, "audio on"));
        print_status();
    } else if (sscanf(line, "audio volume %u %c", &volume, &trailing) == 1 && volume <= 100) {
        adsb_voice_set_volume(volume);
        print_status();
    } else if (!strcmp(line, "status")) print_status();
    else if (*line) printf("Commands: location <latitude> <longitude> | range <1..1000 miles> | clear | status | help\n"
                           "Audio: audio test | audio tone | audio on | audio off | audio volume <0..100>\n");
}

// Give the announcer a callback that passes a completed job to the audio core
static bool submit_announcement(void *context, const adsb_announcement_t *message) {
    (void)context;
    return adsb_voice_enqueue(message);
}

// Keep a partial serial command across calls and skip it if it exceeds the buffer
static void poll_serial(void) {
    static char line[96];
    static unsigned size;
    static bool overflow;
    int c;
    // Read at most one buffer of characters per pass so serial input cannot hold up the main loop
    for (unsigned i = 0; i < 96 && (c = getchar_timeout_us(0)) >= 0; ++i) {
        if (c == '\r' || c == '\n') {
            line[size] = 0;
            if (!overflow) serial_command(line);
            else printf("Command too long.\n");
            size = 0; overflow = false;
        } else if (c == 8 || c == 127) { if (size) --size; }
        else if (c >= 32 && c < 127) {
            if (size+1 < sizeof(line)) line[size++] = (char)c;
            else overflow = true;
        }
    }
}

int main(void) {
    // Set the clock for the supplied VGA timing and reserve PIO and DMA before starting WiFi
    set_sys_clock_khz(150000, true);
    stdio_init_all();
    critical_section_init(&rx_lock);
    adsb_tracker_init(&tracker);
    adsb_announcer_init(&announcer);
    initVGA();
    adsb_map_draw(&tracker, &map, time_us_64()/1000);
    vgaPresent();
    map.error = start_network();
    map.network_ready = !map.error;
    if (map.error) printf("%s\n", map.error);
    // Start the audio core and initialize the physical volume from the slider
    adsb_voice_init();
    adc_init();
    adc_gpio_init(VOLUME_POT_PIN);
    adsb_volume_slider_poll(&volume_slider, read_volume_slider(), &map.controls);
    adsb_voice_set_volume(map.controls.volume);

    // Pull the encoder inputs high and read the initial state before enabling edge interrupts
    gpio_init(ENC_PIN_A);
    gpio_set_dir(ENC_PIN_A, GPIO_IN);
    gpio_pull_up(ENC_PIN_A);

    gpio_init(ENC_PIN_B);
    gpio_set_dir(ENC_PIN_B, GPIO_IN);
    gpio_pull_up(ENC_PIN_B);

    gpio_init(ENC_BUTTON_PIN);
    gpio_set_dir(ENC_BUTTON_PIN, GPIO_IN);
    gpio_pull_up(ENC_BUTTON_PIN);

    encoder_prev_state = read_encoder_state();
    gpio_set_irq_enabled_with_callback(ENC_PIN_A, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true, &gpio_callback);
    gpio_set_irq_enabled(ENC_PIN_B, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true);

    printf("MCP4822 audio: SPI1, GP12 CS, GP14 SCK, GP15 SDI; LDAC to GND; DAC A output.\n");
    printf("Volume slider: GP26 / ADC0, 0-3.3V input, 0-100%% volume.\n");
    print_status();
    uint64_t next_frame_ms = 0;
    uint64_t next_audio_ms = 0;
    uint64_t next_volume_ms = 0;
    uint32_t audio_generation = tracker.generation;
    for (;;) {
        received_packet_t packet;
        // Bound decoding per pass so a busy feed cannot starve controls or drawing
        for (unsigned i = 0; i < RX_CAPACITY && pop_packet(&packet); ++i)
            adsb_tracker_receive_from(&tracker, packet.data, packet.size, packet.arrival_ms, packet.source_id);
        poll_serial();
        uint64_t now = time_us_64()/1000;
        int steps = take_encoder_detents();
        adsb_button_event_t event = adsb_button_poll(&encoder_button, !gpio_get(ENC_BUTTON_PIN), now);
        adsb_voice_status_t audio = adsb_voice_status();
        map.controls.volume = audio.volume;
        map.controls.announcements_enabled = audio.enabled;
        if (now >= next_volume_ms) {
            if (adsb_volume_slider_poll(&volume_slider, read_volume_slider(), &map.controls)) {
                adsb_voice_set_volume(map.controls.volume);
                // Change playback volume immediately and allow up to 100 milliseconds for the display update
                if (next_frame_ms > now+100) next_frame_ms = now+100;
            }
            next_volume_ms = now+VOLUME_POT_INTERVAL_MS;
        }
        if (steps || event != ADSB_BUTTON_NONE) {
            adsb_setting_t applied = adsb_controls_input(&tracker, &map, now, steps, event);
            if (applied == ADSB_SETTING_VOLUME) adsb_voice_set_volume(map.controls.volume);
            if (applied == ADSB_SETTING_ANNOUNCEMENTS)
                adsb_voice_set_enabled(map.controls.announcements_enabled);
            if (applied != ADSB_SETTING_NONE) print_status();
            next_frame_ms = now;
        }
        if (now >= next_audio_ms) {
            // Cancel speech from the old feed after the tracker resets
            if (audio_generation != tracker.generation) {
                adsb_voice_cancel();
                audio_generation = tracker.generation;
            }
            adsb_announcer_poll(&announcer, &tracker, map.latitude, map.longitude, map.range_mi,
                                 now, submit_announcement, NULL);
            next_audio_ms = now+50;
        }
        if (now >= next_frame_ms) {
            adsb_tracker_prune(&tracker, now);
            critical_section_enter_blocking(&rx_lock);
            // Read the callback counters together before drawing the next frame
            map.received = rx_received;
            map.dropped = rx_dropped;
            map.last_packet_ms = rx_last_ms;
            critical_section_exit(&rx_lock);
            if (!map.controls.open) adsb_map_select(&tracker, &map, now, 0);
            // Draw into the back buffer and publish it after the frame is complete
            adsb_map_draw(&tracker, &map, now);
            vgaPresent();
            // Draw the next regular frame after 200 milliseconds even if no new packet arrives
            next_frame_ms = now+200;
        }
        sleep_ms(1);
    }
}

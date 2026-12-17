// Waist sensor prototype: receive a task, detect one down/up, report until ACK.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "hardware/i2c.h"
#include "lwip/netif.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "protocol.h"
#include "body_protocol.h"
#include "mpu6050.h"
#include "squat.h"

#define BODY_SAMPLE_MS 10
#define RETRY_MS 500
// Match the board unit: fast blink while offline, slow blink when connected.
#define BLINK_FAST_MS 100
#define BLINK_SLOW_MS 500
// Set to 1 to capture every sample, 5 for 20 Hz, or 0 to disable raw logs.
#define BODY_LOG_RAW_EVERY 5
static struct udp_pcb *pcb;
static ip_addr_t server;
// Only callback writes these; main accesses them with the lwIP lock.
static uint32_t start_id, ack_id;
static void on_packet(void *arg, struct udp_pcb *upcb, struct pbuf *p,
                      const ip_addr_t *addr, u16_t port) {
    (void)arg; (void)upcb;
    if (!p) return;
    body_message_t msg;
    bool valid = p->tot_len == sizeof msg && pbuf_copy_partial(p, &msg, sizeof msg, 0) == sizeof msg;
    pbuf_free(p);
    if (!valid || !ip_addr_cmp(addr, &server) || port != BODY_PORT ||
        msg.magic != BODY_MAGIC || msg.version != BODY_VERSION || !msg.task_id) return;
    if (msg.type == BODY_START) start_id = msg.task_id;
    if (msg.type == BODY_ACK) ack_id = msg.task_id;
}
static void send_complete(uint32_t id) {
    body_message_t msg = {BODY_MAGIC, BODY_VERSION, BODY_COMPLETE, 0, id};
    cyw43_arch_lwip_begin();
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof msg, PBUF_RAM);
    if (p) { pbuf_take(p, &msg, sizeof msg); udp_sendto(pcb, p, &server, BODY_PORT); pbuf_free(p); }
    cyw43_arch_lwip_end();
}
static int16_t to_mm(float m) {
    float mm = m * 1000.0f;
    return (int16_t)(mm > 32000 ? 32000 : (mm < -32000 ? -32000 : mm));
}
static void send_status(uint32_t id, const squat_t *s, bool imu_ok) {
    body_status_t st = {BODY_MAGIC, BODY_VERSION, BODY_STATUS,
                        (uint8_t)((s->active ? BODY_FLAG_ACTIVE : 0) | (s->down ? BODY_FLAG_DOWN : 0) |
                                  (imu_ok ? BODY_FLAG_IMU_OK : 0)),
                        0, id, to_mm(s->height), to_mm(s->peak), to_mm(s->low), 0};
    cyw43_arch_lwip_begin();
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof st, PBUF_RAM);
    if (p) { pbuf_take(p, &st, sizeof st); udp_sendto(pcb, p, &server, BODY_PORT); pbuf_free(p); }
    cyw43_arch_lwip_end();
}
int main(void) {
    stdio_init_all();
    sleep_ms(1500);
    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) return 1;
    cyw43_arch_enable_sta_mode();
    ip4_addr_t ip, mask, gateway;
    ip4addr_aton(BODY_IP, &ip); ip4addr_aton(SKI_NETMASK, &mask); ip4addr_aton(SKI_GATEWAY_IP, &gateway);
    ipaddr_aton(SKI_SERVER_IP, &server);
    cyw43_arch_lwip_begin();
    netif_set_addr(&cyw43_state.netif[CYW43_ITF_STA], &ip, &mask, &gateway);
    pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    err_t err = pcb ? udp_bind(pcb, IP_ANY_TYPE, BODY_PORT) : ERR_MEM;
    if (err == ERR_OK) udp_recv(pcb, on_packet, NULL);
    cyw43_arch_lwip_end();
    if (err != ERR_OK) { printf("[body] UDP init failed: %d\n", err); return 1; }
    mpu6050_t imu = {.i2c=i2c0, .sda=8, .scl=9, .baud=400000};
    bool imu_ok = mpu6050_init(&imu);
    squat_t squat; squat_init(&squat);
    uint32_t task = 0, pending_complete = 0;
    absolute_time_t next_sample = get_absolute_time(), next_retry = get_absolute_time();
    absolute_time_t next_join = get_absolute_time(), next_log = get_absolute_time();
    absolute_time_t next_blink = get_absolute_time();
    absolute_time_t next_status = get_absolute_time();
    bool led_on = false;
    uint32_t previous_us = time_us_32();
    int read_errors = 0;
#if BODY_LOG_RAW_EVERY
    uint32_t sample_count = 0;
#endif
    while (true) {
        cyw43_arch_lwip_begin();
        uint32_t received_start = start_id, received_ack = ack_id;
        int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        cyw43_arch_lwip_end();
        if (time_reached(next_blink)) {
            led_on = !led_on;
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led_on);
            next_blink = make_timeout_time_ms(link == CYW43_LINK_UP ? BLINK_SLOW_MS : BLINK_FAST_MS);
        }
        // Power saving off after every join (joining can restore it), as on
        // the board and server: with it on, the radio sleeps and packets
        // arrive in bursts, so the server sees the body as disconnected.
        static int last_link = -1;
        if (link == CYW43_LINK_UP && last_link != CYW43_LINK_UP) {
#if SKI_WIFI_POWERSAVE_OFF
            cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
#endif
            printf("[body] WiFi up, power save %s\n", SKI_WIFI_POWERSAVE_OFF ? "off" : "on");
        }
        if (link != CYW43_LINK_UP && last_link == CYW43_LINK_UP) printf("[body] WiFi lost (%d)\n", link);
        last_link = link;
        if (link != CYW43_LINK_UP && time_reached(next_join)) {
            cyw43_arch_wifi_connect_async(SKI_WIFI_SSID, SKI_WIFI_PASSWORD, CYW43_AUTH_WPA2_AES_PSK);
            next_join = make_timeout_time_ms(10000);
            printf("[body] joining WiFi\n");
        }
        if (received_start && received_start != task) {
            task = received_start; pending_complete = 0;
            squat_start(&squat);
            printf("[body] task %lu: waiting for down then up\n", (unsigned long)task);
        }
        if (pending_complete && received_ack == pending_complete) {
            printf("[body] server acknowledged task %lu\n", (unsigned long)pending_complete);
            pending_complete = 0;
        }
        if (pending_complete && link == CYW43_LINK_UP && time_reached(next_retry)) {
            send_complete(pending_complete);
            next_retry = make_timeout_time_ms(RETRY_MS);
        }
        if (time_reached(next_sample)) {
            next_sample = make_timeout_time_ms(BODY_SAMPLE_MS);
            uint32_t now = time_us_32();
            float dt = (now - previous_us) / 1000000.0f;
            previous_us = now;
            mpu6050_raw_t raw;
            if (imu_ok && mpu6050_read(&imu, &raw)) {
                read_errors = 0;
#if BODY_LOG_RAW_EVERY
                if (++sample_count % BODY_LOG_RAW_EVERY == 0)
                    printf("imu,%lu,%d,%d,%d,%d,%d,%d,%.4f,%.4f\n",
                           (unsigned long)now, raw.ax, raw.ay, raw.az, raw.gx, raw.gy, raw.gz,
                           (double)squat.height, (double)squat.velocity);
#endif
                if (squat_update(&squat, &raw, dt)) {
                    pending_complete = task; next_retry = get_absolute_time();
                    printf("[body] squat detected; reporting task %lu\n", (unsigned long)task);
                }
            } else if (++read_errors >= 5) {
                printf("[body] IMU error; restarting motion estimate\n");
                imu_ok = mpu6050_init(&imu); read_errors = 0;
                bool was_active = squat.active; squat_init(&squat);
                if (was_active) squat_start(&squat);
            }
        }
        if (link == CYW43_LINK_UP && time_reached(next_status)) {
            send_status(task, &squat, imu_ok);
            next_status = make_timeout_time_ms(BODY_STATUS_EVERY_MS);
        }
        if (time_reached(next_log)) {
            printf("[body] link=%d active=%d down=%d h=%.3f v=%.3f\n", link, squat.active, squat.down, (double)squat.height, (double)squat.velocity);
            next_log = make_timeout_time_ms(1000);
        }
        sleep_ms(1);
    }
}

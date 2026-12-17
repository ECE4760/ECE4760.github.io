#include "body_link.h"
#include "body_protocol.h"
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include <stdio.h>

static struct udp_pcb *pcb;
static ip_addr_t body_addr;
static uint32_t current_id, completed_id;
static bool pending, completed_event;
static absolute_time_t next_send;
static body_status_t last_status;
static absolute_time_t last_status_at;
static bool have_status;
static volatile uint32_t gap_count, last_gap_ms;   // status gaps over 300 ms

// Called with the lwIP lock already held.
static void send_message(uint8_t type, uint32_t id) {
    body_message_t msg = {BODY_MAGIC, BODY_VERSION, type, 0, id};
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof msg, PBUF_RAM);
    if (!p) return;
    pbuf_take(p, &msg, sizeof msg);
    udp_sendto(pcb, p, &body_addr, BODY_PORT);
    pbuf_free(p);
}
static void receive(void *arg, struct udp_pcb *upcb, struct pbuf *p,
                    const ip_addr_t *addr, u16_t port) {
    (void)arg; (void)upcb;
    if (!p) return;
    if (p->tot_len == sizeof(body_status_t)) {          // squat estimate, ~20 Hz
        body_status_t st;
        bool ok = pbuf_copy_partial(p, &st, sizeof st, 0) == sizeof st;
        pbuf_free(p);
        if (ok && ip_addr_cmp(addr, &body_addr) && st.magic == BODY_MAGIC &&
            st.version == BODY_VERSION && st.type == BODY_STATUS) {
            absolute_time_t now = get_absolute_time();
            int64_t gap_ms = have_status ? absolute_time_diff_us(last_status_at, now) / 1000 : 0;
            if (gap_ms > 300) gap_count++, last_gap_ms = (uint32_t)gap_ms;
            last_status = st;
            last_status_at = now;
            have_status = true;
        }
        return;
    }
    body_message_t msg;
    bool valid = p->tot_len == sizeof msg &&
        pbuf_copy_partial(p, &msg, sizeof msg, 0) == sizeof msg;
    pbuf_free(p);
    if (!valid || !ip_addr_cmp(addr, &body_addr) || port != BODY_PORT ||
        msg.magic != BODY_MAGIC || msg.version != BODY_VERSION ||
        msg.type != BODY_COMPLETE || msg.task_id != current_id || !current_id)
        return;
    // Acknowledge duplicates too, in case the previous ACK was lost.
    send_message(BODY_ACK, msg.task_id);
    if (pending) {
        pending = false;
        completed_id = msg.task_id;
        completed_event = true;
    }
}
bool body_link_init(void) {
    ipaddr_aton(BODY_IP, &body_addr);
    cyw43_arch_lwip_begin();
    pcb = udp_new_ip_type(IPADDR_TYPE_ANY);
    err_t err = pcb ? udp_bind(pcb, IP_ANY_TYPE, BODY_PORT) : ERR_MEM;
    if (err == ERR_OK) udp_recv(pcb, receive, NULL);
    cyw43_arch_lwip_end();
    return err == ERR_OK;
}
bool body_link_start(void) {
    cyw43_arch_lwip_begin();
    if (pending) { cyw43_arch_lwip_end(); return false; }
    // A changing boot-time seed avoids immediately reusing an old task ID.
    if (!current_id) current_id = time_us_32() | 1u;
    else if (++current_id == 0) ++current_id;
    pending = true;
    send_message(BODY_START, current_id);
    next_send = make_timeout_time_ms(500);
    cyw43_arch_lwip_end();
    printf("[body] started task %lu\n", (unsigned long)current_id);
    return true;
}
void body_link_poll(void) {
    cyw43_arch_lwip_begin();
    if (pending && time_reached(next_send)) {
        send_message(BODY_START, current_id);
        next_send = make_timeout_time_ms(500);
    }
    cyw43_arch_lwip_end();
}
// Report status gaps (the screen calls the body "not connected" after 500 ms)
void body_link_report_gaps(void) {
    static uint32_t reported;
    uint32_t n = gap_count;
    if (n != reported) {
        printf("[body] status gap %lu ms (%lu gaps so far)\n", (unsigned long)last_gap_ms, (unsigned long)n);
        reported = n;
    }
}
bool body_link_take_completed(uint32_t *id) {
    cyw43_arch_lwip_begin();
    bool result = completed_event;
    if (result) { *id = completed_id; completed_event = false; }
    cyw43_arch_lwip_end();
    return result;
}

void body_link_status(body_status_view_t *out) {
    cyw43_arch_lwip_begin();
    body_status_t st = last_status;
    bool have = have_status;
    absolute_time_t at = last_status_at;
    uint32_t want = current_id;
    bool waiting = pending;
    cyw43_arch_lwip_end();
    out->live = have && absolute_time_diff_us(at, get_absolute_time()) < 500000;
    out->for_task = waiting && st.task_id == want;
    out->active = st.flags & BODY_FLAG_ACTIVE;
    out->down = st.flags & BODY_FLAG_DOWN;
    out->imu_ok = st.flags & BODY_FLAG_IMU_OK;
    out->height_m = st.height_mm / 1000.0f;
    out->peak_m = st.peak_mm / 1000.0f;
    out->low_m = st.low_mm / 1000.0f;
}

/* =======================================================================================
 * controller_link.h  
 * ---------------------------------------------------------------------------------------
 * Turns Pico 2 W into a console controller:
 *   1. joins the console's Wi-Fi network "PicoConsole" 
 *   2. says HELLO (its kind) to the console at 192.168.22.1 twice a second,
 *   3. reads the thumbstick and the buttons itself and sends them 100 times a second,
 *   4. listens for the console's answer: player number and which game to run.
 * ======================================================================================= */

#ifndef CONTROLLER_LINK_H
#define CONTROLLER_LINK_H

// pico basics: GPIO, timers
#include "pico/stdlib.h"

// analog inputs for the thumbstick
#include "hardware/adc.h"

// the chip's unique serial number (give each controller its own ID)
#include "pico/unique_id.h"

// wi-fi chip driver
#include "pico/cyw43_arch.h"

// lwIP UDP
#include "lwip/udp.h"

// sscanf / snprintf
#include <stdio.h>

// memcpy
#include <string.h>

// fabsf
#include <math.h>

// abs
#include <stdlib.h>

// ====================== SETTINGS ===================================

// the console's network name 
#ifndef CTL_SSID
#define CTL_SSID          "PicoConsole"
#endif

// its password 
#ifndef CTL_PASS
#define CTL_PASS          "picoconsole4760"
#endif

// thumbstick x (ADC0)
#ifndef CTL_PIN_X
#define CTL_PIN_X         26
#endif

// thumbstick y (ADC1)
#ifndef CTL_PIN_Y
#define CTL_PIN_Y         27
#endif

// joystick push switch (not used anymore)
#ifndef CTL_PIN_SW
#define CTL_PIN_SW        20
#endif

// button that sends BT_16 (kart drift, brawl heavy)
#ifndef CTL_PIN_B16
#define CTL_PIN_B16       16
#endif

// button that sends BT_17 (brawl shield, menus BACK)
#ifndef CTL_PIN_B17
#define CTL_PIN_B17       17
#endif

// button that sends BT_18 (kart item, brawl quick, menus OK)
#ifndef CTL_PIN_B18
#define CTL_PIN_B18       18
#endif

// guitar controller's extra buttons (not wired on the other controllers)
#ifndef CTL_PIN_B15
#define CTL_PIN_B15       -1
#endif

// guitar controller's extra button
#ifndef CTL_PIN_B19
#define CTL_PIN_B19       -1
#endif

// 1 if a thumbstick is wired
#ifndef CTL_HAS_STICK
#define CTL_HAS_STICK     1
#endif

// 1 = the controller is held sideways (thumbstick on the left, buttons on the right, Pico at the
// far left), so the stick module is turned a quarter turn: its axes are swapped to match the player hold
#ifndef CTL_STICK_TURNED
#define CTL_STICK_TURNED  1
#endif

// after that: flip left / right if it is still backwards on a controller
#ifndef CTL_INVERT_X
#define CTL_INVERT_X      0
#endif

// after that: flip up / down if it is still backwards on a controller
#ifndef CTL_INVERT_Y
#define CTL_INVERT_Y      0
#endif

// the on-board LED stays ON the whole time the board has power 

// ====================== CONSTANTS ===================================

// controller kinds:
// bowling controller
#define CTL_BOWL          1

// guitar controller
#define CTL_GUITAR        2

// stick controller
#define CTL_STICK         3

// the console's address and ports
#define CTL_HUB_IP        "192.168.22.1"

// console listens here
#define CTL_HUB_PORT      4760

// we listen here
#define CTL_MY_PORT       4761

// ====================== STATE ===================================

// our kind and whether we serve a game page
static int ctl_kind = CTL_STICK; static bool ctl_web = false;

// our ID (from the Wi-Fi chip's MAC address)
static uint32_t ctl_id = 0;

// the UDP "socket"
static struct udp_pcb *ctl_pcb = NULL;

// the console's address
static ip_addr_t ctl_hub;

// joined the network? time of the last answer from the console
static bool ctl_joined = false; static uint64_t ctl_last_answer = 0;

// player number and game the console wants (from its last answer)
static volatile int ctl_player_no = 0, ctl_game_no = 0;

// from the console's status packet: a count that goes up each time its pause menu asks for the game's own
// selection screen (song selection), and 1 while its pause menu or 3-2-1 countdown is up (the game should freeze)
static volatile int ctl_act_no = 0, ctl_paused = 0;

// stick center (measured at start), last buttons sent, next hello / pad time, last join attempt
static float ctl_cx = 2048.0f, ctl_cy = 2048.0f; static int ctl_last_held = -1; static uint64_t ctl_next_hello = 0, ctl_next_pad = 0, ctl_join_t = 0;

// ====================== HELPERS ===================================

// sets up one button pin (pull-up, pressed = 0); -1 = not wired
static void ctl_pin(int pin) {

    // not wired
    if (pin < 0) return;

    // claim it as an input with a pull-up
    gpio_init(pin); gpio_set_dir(pin, GPIO_IN); gpio_pull_up(pin);
}

// true if a button is pressed (false if not wired)
static bool ctl_down(int pin) {

    // pressed reads 0
    return pin >= 0 && !gpio_get(pin);
}

// one stick axis: raw ADC reading -> -100 to 100 with a dead zone
static int ctl_axis(int input, float center) {

    // read it
    adc_select_input(input); float raw = adc_read();

    // scaled separately on each side of the center
    float v = raw >= center ? (raw - center) / (4095.0f - center) : (raw - center) / center;

    // dead zone
    if (fabsf(v) < 0.14f) return 0;

    // stretched so it still reaches ±100
    v = (v > 0 ? v - 0.14f : v + 0.14f) / 0.86f;

    // limited
    return (int)(fmaxf(-1.0f, fminf(1.0f, v)) * 100.0f);
}

// sends one text packet to the console
static void ctl_send(const char *t) {

    // not on the network yet
    if (!ctl_joined || !ctl_pcb) return;

    // length
    int n = (int)strlen(t);

    // lwIP lock
    cyw43_arch_lwip_begin();

    // a packet buffer
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);

    // fill it and send it
    if (p) { memcpy(p->payload, t, n); udp_sendto(ctl_pcb, p, &ctl_hub, CTL_HUB_PORT); pbuf_free(p); }

    // release the lock
    cyw43_arch_lwip_end();
}

// called by lwIP when the console answers: "W <slot> <player> <game>"
static void ctl_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {

    // copy the text out
    char t[48]; int n = pbuf_copy_partial(p, t, sizeof t - 1, 0); t[n] = 0;

    // done with the buffer
    pbuf_free(p);

    // the numbers
    int slot = 0, pl = 0, game = 0, act = 0, pz = 0;

    // a status packet: "W slot player game [act paused]"
    int got = (t[0] == 'W') ? sscanf(t + 1, "%d %d %d %d %d", &slot, &pl, &game, &act, &pz) : 0;

    // the first three always; the last two when the console sends them
    if (got >= 3) { ctl_player_no = pl; ctl_game_no = game; ctl_last_answer = time_us_64(); if (got >= 5) { ctl_act_no = act; ctl_paused = pz; } }
}


// ====================== THE THREE CALLS ===================================

// joins the console's network and starts the link (call after cyw43_arch_init())
static void ctl_begin(int kind, bool web) {

    // remember who we are
    ctl_kind = kind; ctl_web = web;

    // every button
    ctl_pin(CTL_PIN_B16); ctl_pin(CTL_PIN_B17); ctl_pin(CTL_PIN_B18); ctl_pin(CTL_PIN_SW); ctl_pin(CTL_PIN_B15); ctl_pin(CTL_PIN_B19);

#if CTL_HAS_STICK

    // the thumbstick's analog pins
    adc_init(); adc_gpio_init(CTL_PIN_X); adc_gpio_init(CTL_PIN_Y);

    // its rest position: average 64 readings (don't touch the stick at power-up!)
    float sx = 0, sy = 0; for (int i = 0; i < 64; i++) { adc_select_input(CTL_PIN_X - 26); sx += adc_read(); adc_select_input(CTL_PIN_Y - 26); sy += adc_read(); sleep_us(500); }

    // the center (or the middle, if it was pushed)
    ctl_cx = fabsf(sx / 64 - 2048) > 700 ? 2048 : sx / 64; ctl_cy = fabsf(sy / 64 - 2048) > 700 ? 2048 : sy / 64;
#endif

    // our ID, from the chip's own unique serial number
    pico_unique_board_id_t uid; pico_get_unique_board_id(&uid);

    // fold the 8 bytes into 4
    ctl_id = ((uint32_t)uid.id[0] << 24 | uid.id[1] << 16 | uid.id[2] << 8 | uid.id[3]) ^ ((uint32_t)uid.id[4] << 24 | uid.id[5] << 16 | uid.id[6] << 8 | uid.id[7]);

    // never 0 (0 = "no controller" in places)
    if (ctl_id == 0) ctl_id = 1;

    // be a Wi-Fi client (station)
    cyw43_arch_enable_sta_mode();

    // no power saving (it would add lag)
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);

    // the console's address
    ipaddr_aton(CTL_HUB_IP, &ctl_hub);

    // the UDP socket for packets from the console
    cyw43_arch_lwip_begin(); ctl_pcb = udp_new(); udp_bind(ctl_pcb, IP_ANY_TYPE, CTL_MY_PORT); udp_recv(ctl_pcb, ctl_recv, NULL); cyw43_arch_lwip_end();

    // power light on
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);

    // start joining (finishes in the background; ctl_poll watches it)
    cyw43_arch_wifi_connect_async(CTL_SSID, CTL_PASS, CYW43_AUTH_WPA2_AES_PSK); ctl_join_t = time_us_64();

    // tell the serial monitor
    printf("# controller kind %d (id %08lx) joining '%s'\n", kind, (unsigned long)ctl_id, CTL_SSID);
}


// keeps the link going: call every loop
static void ctl_poll(void) {

    // the time now
    uint64_t now = time_us_64();

    // network state (link up = joined and has an address)
    int st = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);

    // just joined
    if (st == CYW43_LINK_UP && !ctl_joined) {

        // on the network
        ctl_joined = true; printf("# joined the console's network\n");

        // make sure radio power saving is OFF now that we are connected
        cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);

        // power light on (once; talking to the Wi-Fi chip costs time, so it is not repeated)
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
    }

    // the network state changed: say so on the serial monitor (3 = joined with an address, 1 = joining, 2 = no address yet, <0 = failed)
    static int st_old = 99; if (st != st_old) { printf("# wi-fi link state %d\n", st); st_old = st; }

    // not joined: after a failure try again every 4 s; if joining hangs (no answer / no address) start over after 30 s
    // (never interrupt a join that is still going: that caused drop-outs)
    if (st != CYW43_LINK_UP) {

        // a join just ended: remember when, so the timers below count from now
        if (ctl_joined) ctl_join_t = now;

        // not on the network
        ctl_joined = false;

        // failed (wrong password, network not found, link down), or stuck far too long
        bool failed = st != CYW43_LINK_JOIN && st != CYW43_LINK_NOIP;

        // try again
        if ((failed && now - ctl_join_t > 4000000u) || now - ctl_join_t > 30000000u) { printf("# joining '%s' again\n", CTL_SSID); cyw43_arch_wifi_connect_async(CTL_SSID, CTL_PASS, CYW43_AUTH_WPA2_AES_PSK); ctl_join_t = now; }
    }

    // hello twice a second
    if (now >= ctl_next_hello) { char t[40]; snprintf(t, sizeof t, "H %d %08lx %d", ctl_kind, (unsigned long)ctl_id, ctl_web); ctl_send(t); ctl_next_hello = now + 500000; }

    // buttons held right now (BT_ bits: 16, 17, 18, stick, 15, 19)
    int held = ctl_down(CTL_PIN_B16) | ctl_down(CTL_PIN_B17) << 1 | ctl_down(CTL_PIN_B18) << 2 | ctl_down(CTL_PIN_SW) << 3 | ctl_down(CTL_PIN_B15) << 4 | ctl_down(CTL_PIN_B19) << 5;

    // look at the stick every 10 ms (and at once when a button changes)
    if (now >= ctl_next_pad || held != ctl_last_held) {
        // stick (zero if there is none)
        int x = 0, y = 0;

#if CTL_HAS_STICK
        // read both axes
        int ax = ctl_axis(CTL_PIN_X - 26, ctl_cx), ay = -ctl_axis(CTL_PIN_Y - 26, ctl_cy);

#if CTL_STICK_TURNED
        // held sideways: the module's "up" points to the player's left, its "right" points down
        x = ay; y = -ax;
#else
        // held the module's own way up (its y reading falls when pushed up, hence the minus above)
        x = ax; y = ay;
#endif

        // flip if needed
        if (CTL_INVERT_X) x = -x;

        // flip if needed
        if (CTL_INVERT_Y) y = -y;
#endif

        // last stick values sent, and when the last packet went out
        static int last_x = 999, last_y = 999; static uint64_t last_sent = 0;

        // send only when something changed (a button, or the stick by 4 % or more), or every 0.1 s as a
        // "still here": an idle controller sends 10 packets a second instead of 100, so the air stays clear
        bool changed = held != ctl_last_held || abs(x - last_x) >= 4 || abs(y - last_y) >= 4;

        // send "P id x y held"
        if (changed || now - last_sent >= 100000) { char t[48]; snprintf(t, sizeof t, "P %08lx %d %d %d", (unsigned long)ctl_id, x, y, held); ctl_send(t); last_x = x; last_y = y; last_sent = now; }

        // look again in 10 ms
        ctl_next_pad = now + 10000; ctl_last_held = held;
    }

}


// the game the console wants this controller to run: 0 = be a pad, 1 = bowling, 2 = Guitar Zero, 3 = Color Recall
static int ctl_game(void) {
    // the last answer (0 if the console is silent)
    return (time_us_64() - ctl_last_answer < 2000000u) ? ctl_game_no : 0;
}

// player number given by the console (1-3), or 0
static int ctl_player(void) {
    // from the last answer
    return ctl_player_no;
}

// true while the console is answering
static bool ctl_online(void) {
    // an answer in the last 2 s
    return ctl_joined && time_us_64() - ctl_last_answer < 2000000u;
}

#endif
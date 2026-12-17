/* =======================================================================================
 * console.c  - PicoStation CONSOLE (the hub): one Pico 2 W, up to 3 Wi-Fi controllers, 5 games
 * ECE 4760 - Itohan Eke, Modupe Ogunmekan, Rayanu Adam
 * ---------------------------------------------------------------------------------------
 * WHAT IT DOES
 *   1. Makes its own Wi-Fi network "PicoConsole" (192.168.22.1) with a tiny DHCP server
 * 
 *   2. Serves the console screen to the laptop's browser (http://192.168.22.1) and streams
 *      everything it draws as Server-Sent Events.
 * 
 *   3. Listens for controllers on UDP port 4760.
 * 
 *   4. HOME screen: any controller's stick picks one of 5 games, then OK; BACK goes back.
 * 
 *   5. CONTROLLER CHECK: the console asks for the right controller and only goes on when 
 *      that kind of controller answers.
 * 
 *   6. Pico Bowl, Guitar Zero and Color Recall still run ON their own controller
 *      The console tells that controller "GAME n"

 *   7. Pico Kart and Brawl Arena run HERE, on the console, for 1-3 human players plus computer
 *      players. Other controllers can join in the lobby. The kart race uses split screen 
 * 
 *   8. The PAUSE button on the console's own breadboard (GP19) pauses and opens a popup menu
 * ======================================================================================= */

 
// ====================== INCLUDES ===================================

// standard input/output: printf (debug lines over USB)
#include <stdio.h>

// string helpers: memset, memcpy, memmove, strncmp, strlen
#include <string.h>

// variable argument lists for the message builder
#include <stdarg.h>

// math: sinf, cosf, atan2f, sqrtf, expf
#include <math.h>

// atoi, strtol and abs
#include <stdlib.h>

// pico basics: GPIO, sleep, timers
#include "pico/stdlib.h"

// hardware random numbers (for the multiplayer AIs and the item roulette)
#include "pico/rand.h"

// wi-fi chip driver (also drives the on-board LED)
#include "pico/cyw43_arch.h"

// lwIP UDP: the DHCP server and the controller link
#include "lwip/udp.h"

// lwIP TCP: the web server
#include "lwip/tcp.h"

// lwIP network interface: to set the access point's IP address
#include "lwip/netif.h"

// ====================== CHANGEABLE SETTINGS ===================================

// the console's Wi-Fi network 
#define WIFI_SSID        "PicoConsole"

// its password 
#define WIFI_PASS        "picoconsole4760"

// the network is 192.168.AP_SUBNET.x and the console is .1
#define AP_SUBNET        22

// Wi-Fi channel
#define WIFI_CHANNEL     11

// pick the quietest of channels 1, 6 and 11 at power-up 
// (0 = always use WIFI_CHANNEL, # = scan and pick quietest chanell)
#define WIFI_AUTO_CHANNEL 11


// UDP port the console listens on for controllers
#define CTL_PORT         4760


// a controller sends its stick and buttons at least every 100 ms: a gap longer than this means its link stalled
#define STALL_US         300000

// after a stall, its backed-up packets arrive all at once: ignore their presses and stick for this long
#define CATCHUP_US       250000


// UDP port the controllers listen on for the console's replies
#define CTL_REPLY_PORT   4761


// a controller that has sent nothing for this long is treated as switched off 
#define CTL_TIMEOUT_MS   6000

// after every change of screen, controller input is ignored this long while the TV shows "Please wait" (ms)
#define WAIT_MS          800

// a controller game (bowling, guitar zero, color recall) whose controller drops out waits this long for it (ms)
#define EXT_WAIT_MS      30000


// the console's own PAUSE button: (GP19 = physical pin 25)
#define HUB_BTN_PIN      19

// the button must read pressed this long before it counts (ms, removes contact bounce)
#define HUB_DEBOUNCE_MS  30


// laps in a race
#define KART_LAPS        3

// lives in a fight
#define BRAWL_STOCKS     3

// fight time limit (s)
#define BRAWL_TIME_S     180

// ====================== BUTTON BITS (the same in every controller's packets) ===================================

// BT_16: kart drift, brawl heavy attack (middle button)
#define BT_16            0x01

// BT_17: brawl shield, menus BACK (rightmost button)
#define BT_17            0x02

// BT_18: kart item, brawl quick attack, menus OK (leftmost button) (the BOWLING grip sends it too)
#define BT_18            0x04


// stick push switch (GP20): no longer used (quit / HOME is the hub button)
#define BT_SW            0x08


// GP15 (extra button for guitar controller only)
#define BT_15            0x10

// GP19 (extra button for guitar controller only)
#define BT_19            0x20

// ====================== TIMING ===================================

// main loop period: 1000 µs
#define LOOP_US          1000

// one game step: 1/60 s
#define STEP_US          16667

// game step length in seconds (used by the physics)
#define DT               (1.0f / 60.0f)

// send a game frame every 2nd step (30 frames a second over Wi-Fi)
#define FRAME_DIV        2

// ====================== MODES (which screen the console shows) ===================================

// home screen: pick a game
#define MODE_HOME        0

// pico kart (runs here)
#define MODE_KART        1

// brawl arena (runs here)
#define MODE_BRAWL       2

// controller check: waiting for the right controller to answer
#define MODE_CHECK       3

// a game running on a controller (bowling or guitar): the TV shows that controller's page
#define MODE_EXT         4

// lobby: other controllers may join pico kart / brawl arena
#define MODE_LOBBY       5


// kart screens
#define KS_VEHICLE       0

// choose a course
#define KS_COURSE        1

// racing
#define KS_RACE          2

// results
#define KS_RESULTS       3


// brawl screens: choose fighters
#define BS_CHAR          0

// choose a stage
#define BS_STAGE         1

// fighting
#define BS_FIGHT         2

// results
#define BS_RESULTS       3


// the five games on the home screen (order of the tiles)
#define G_BOWL           0

// guitar zero (guitar controller)
#define G_RUSH           1

// color recall (guitar controller)
#define G_RECALL         2

// pico kart (1-3 players)
#define G_KART           3

// brawl arena (1-3 players)
#define G_BRAWL          4

// how many games
#define NGAMES           5

// ====================== CONTROLLERS (what the console knows about each one) ===================================

// controller kinds (sent in their HELLO)
#define CT_NONE          0

// bowling controller (IMU + grip)
#define CT_BOWL          1

// guitar controller (5 buttons)
#define CT_GUITAR        2

// stick controller (thumbstick + 3 buttons)
#define CT_STICK         3

// how many controllers can be connected at once
#define NCTL             3

// one controller
typedef struct {
    // connected?
    bool on;

    // kind (CT_)
    int type;

    // its own ID (from its chip's unique ID), so a restart keeps the same slot
    uint32_t id;

    // where to send replies
    ip_addr_t ip;

    // true if it serves its own game page (bowling / guitar)
    bool web;

    // time of its last packet (µs)
    uint64_t last_us;

    // time of its last stick / button packet (µs), 
    // and the end of the catch-up window after a stall (µs)
    uint64_t last_pad_us, stale_until;

    // stick (-1..+1) and buttons held, from its last packet
    float x, y; uint8_t held;

    // buttons pressed / released since the last game step
    uint8_t press_acc, rel_acc;

    // packets received (shown on the TV's controller dock)
    uint32_t pkts;

    // the player number it is playing as (1-3), or 0
    int player;
} ctl_t;


// the controller slots (filled by the UDP receive callback)
static ctl_t ctls[NCTL];

// ====================== GLOBAL STATE ===================================

// which screen
static int g_mode = MODE_HOME;

// screen inside the game (KS_ / BS_ values)
static int g_sub = 0;

// menu cursor
static int g_cursor = 0;

// the game picked on the home screen (G_), and the controller that passed the check
static int g_pick = 0, g_check_ctl = -1;


// paused by the hub button? (the screen underneath stops while true)
static bool g_paused = false;

// the highlighted pause option, and how many there are (3 in kart / brawl, 2 elsewhere)
static int g_pause_sel = 0, g_pause_n = 2;

// why the game is paused: 0 = the PAUSE button, 1-3 = that player's controller dropped out
static int g_pause_why = 0;

// after RESUME in a race or fight: everything stays frozen until this time (µs) while the TV counts 3, 2, 1
static uint64_t g_count_until = 0;

// goes up each time the pause menu chooses "Quit to song selection" in Guitar Zero (sent to the controller)
static int g_ext_act = 0;


// input is ignored until this time (µs) after a change of screen, and the TV says "Please wait"
static uint64_t g_wait_until = 0;

// when the controller running a controller game dropped out (µs), 0 = it is there
static uint64_t g_ext_off_since = 0;


// home screen row the stick is on: 0 = the game tiles, 1 = the top bar buttons
static int g_home_row = 0;

// the highlighted top bar button: 0 = controller guide, 1 = full screen 
static int g_top_sel = 0;

// the controller guide pop-up: 0 = closed, 1-6 = the page showing (home, then the five games)
static int g_help = 0;

// guide page asked for by the mouse on the page (-1 = no request), handled on the next game step
static volatile int ui_help_req = -1;


// (written further down) what the TV shows over the screen, and opening the pause menu
static int wait_kind(void);

// (written further down)
static void pause_open(void);


// one controller's stick and buttons for one game step (shared by people and computer players)
typedef struct {
    // stick position, each -1..+1 (right and up are positive)
    float x, y;

    // buttons held (BT_ bits)
    uint8_t held;

    // buttons pressed since the last step
    uint8_t press;

    // buttons released since the last step
    uint8_t rel;
} pad_t;


// each controller's pad this step
static pad_t cpad[NCTL];


// the menu pad: every connected controller merged (anyone can drive the home screen)
static pad_t mpad;

// players: which controller each one uses (-1 = computer); players 0..nhum-1 are people
static int plr_ctl[4] = { -1, -1, -1, -1 };

// how many people are playing pico kart / brawl arena (1-3)
static int nhum = 1;


// each player's pad this step (zero for computer players)
static pad_t ppad[4];


// a page just opened the event stream: send it everything
static volatile bool link_hello = false;

// random number state
static uint32_t rng_s = 1;


// ====================== MATH HELPERS ===================================

// pi
#define PI_F 3.14159265f

// keeps v between lo and hi
static float clampf(float v, float lo, float hi) {
    // below the range
    if (v < lo) return lo;
    // above the range
    if (v > hi) return hi;
    // inside
    return v;
}

// moves v toward target by at most step
static float approach(float v, float target, float step) {

    // below: go up, but not past the target
    if (v < target) return (v + step > target) ? target : v + step;

    // above: go down, but not past the target
    return (v - step < target) ? target : v - step;
}

// wraps an angle to -pi..+pi
static float wrap_pi(float a) {
    // too big: take full turns off
    while (a > PI_F) a -= 2.0f * PI_F;
    // too small: add full turns
    while (a < -PI_F) a += 2.0f * PI_F;
    // done
    return a;
}

// sign of v: -1, 0 or +1
static float signf(float v) {
    // positive, negative, or zero
    return (v > 0.0f) ? 1.0f : (v < 0.0f) ? -1.0f : 0.0f;
}

// seeds the generator from the hardware random source
static void rng_seed(void) {
    // never zero (xorshift would get stuck)
    do rng_s = get_rand_32(); while (rng_s == 0);
}

// next random 32-bit number (xorshift32)
static uint32_t rng_next(void) {
    // shift-xor steps
    rng_s ^= rng_s << 13;
    // second step
    rng_s ^= rng_s >> 17;
    // third step
    rng_s ^= rng_s << 5;
    // result
    return rng_s;
}

// random number from 0.0 to just under 1.0
static float rndf(void) {
    // use the top 24 bits
    return (float)(rng_next() >> 8) / 16777216.0f;
}

// random whole number from 0 to n-1
static int rnd(int n) {
    // take the remainder
    return (int)(rng_next() % (uint32_t)n);
}


// ====================== LINK (messages to the TV page over Wi-Fi) ===================================

// size of the outbox: important messages wait here until there is room to send them
#define OUTQ_SIZE        8192

// the waiting text
static char outq[OUTQ_SIZE];

// how many characters are waiting
static int outq_len = 0;

// the browser connection that receives the stream (one viewer at a time)
static struct tcp_pcb *sse_pcb = NULL;

// true if a page is connected and listening
static bool link_up(void) {
    // a browser has the event stream open
    return sse_pcb != NULL;
}

// how many bytes can be sent right now without waiting
static int link_room(void) {
    // room in lwIP's send buffer, if a viewer is connected (and not too much already queued)
    return (sse_pcb != NULL && tcp_sndqueuelen(sse_pcb) < 12) ? (int)tcp_sndbuf(sse_pcb) : 0;
}

// sends bytes that are known to fit (link_room() checked first)
static void link_write(const char *s, int n) {
    // queue them in lwIP (copied) and push them out
    if (tcp_write(sse_pcb, s, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) tcp_output(sse_pcb);
}

// wraps a message: USB = one text line "name {json}", Wi-Fi = one Server-Sent Event
static int msg_build(char *buf, int size, const char *name, const char *fmt, va_list ap) {
    
    // event name line, then the data line
    int n = snprintf(buf, size, "event: %s\ndata: {", name);

    // the JSON fields
    n += vsnprintf(buf + n, size - n, fmt, ap);

    // too long for the buffer: give up
    if (n > size - 5) return -1;

    // close the JSON and end the event with a blank line
    n += snprintf(buf + n, size - n, "}\n\n");

    // length
    return n;
}

// queues an important message (menus, setups, events, results): never dropped while there is room
static bool q_event(const char *name, const char *fmt, ...) {
    
    // nobody listening: drop it (a page that connects later gets a fresh start)
    if (!link_up()) return false;

    // room for one message
    char buf[1400];

    // the list of extra arguments
    va_list ap;

    // start reading them
    va_start(ap, fmt);

    // build it
    int n = msg_build(buf, sizeof buf, name, fmt, ap);

    // done reading them
    va_end(ap);

    // too long, or no room in the outbox
    if (n < 0 || outq_len + n > OUTQ_SIZE) return false;

    // copy it into the outbox
    memcpy(outq + outq_len, buf, n);

    // count it
    outq_len += n;

    // queued
    return true;
}

// sends a game frame only if nothing else is waiting and it fits right now: "newest data wins"
static void send_frame(const char *name, const char *fmt, ...) {
    
    // room for one frame
    static char buf[1800];

    // take the lwIP lock before touching the connection
    cyw43_arch_lwip_begin();

    // only with a listener and an empty outbox
    if (link_up() && outq_len == 0) {
        
        // the list of extra arguments
        va_list ap;

        // start reading them
        va_start(ap, fmt);

        // build it
        int n = msg_build(buf, sizeof buf, name, fmt, ap);

        // done reading them
        va_end(ap);

        // fits in the link's buffer: send it now
        if (n > 0 && n <= link_room()) link_write(buf, n);

        // bigger than the buffer (USB's holds only 64 bytes): put it in the outbox, which sends it in pieces
        else if (n > 0 && n <= OUTQ_SIZE) { memcpy(outq, buf, n); outq_len = n; }
    }

    // release the lock
    cyw43_arch_lwip_end();
}

// sends as much of the outbox as there is room for (called every loop)
static void outq_flush(void) {
    
    // take the lwIP lock
    cyw43_arch_lwip_begin();

    // nobody listening: empty the outbox
    if (!link_up()) outq_len = 0;

    // something waiting
    if (outq_len > 0) {
        // bytes to send now
        int n = outq_len;

        // no more than 1 KB at a time
        if (n > 1024) n = 1024;

        // no more than there is room for
        int room = link_room();

        // limit to the room
        if (n > room) n = room;

        // send and remove them from the outbox
        if (n > 0) { link_write(outq, n); memmove(outq, outq + n, outq_len - n); outq_len -= n; }
    }

    // release the lock
    cyw43_arch_lwip_end();
}


// ====================== CONTROLLER INPUTS (from the UDP packets) ===================================

// finds the slot of a controller by its ID, or a free slot for a new one (-1 if all 3 are taken)
static int ctl_slot(uint32_t id) {

    // the same controller (it may have restarted)
    for (int i = 0; i < NCTL; i++) if (ctls[i].id == id && ctls[i].type != CT_NONE) return i;

    // a slot that is free or timed out
    for (int i = 0; i < NCTL; i++) if (!ctls[i].on) return i;

    // full
    return -1;
}

// copies every controller's input into this step's pads, and works out the menu pad and player pads
static void inputs_step(void) {

    // the time now
    uint64_t now = time_us_64();

    // hold the network callbacks off while copying
    cyw43_arch_lwip_begin();

    // each controller
    for (int i = 0; i < NCTL; i++) {

        // the controller
        ctl_t *C = &ctls[i];

        // silent for too long: switched off
        if (C->on && now - C->last_us > (uint64_t)CTL_TIMEOUT_MS * 1000u) { C->on = false; C->held = 0; printf("# [%lu s] controller %d lost\n", (unsigned long)(now / 1000000), i); }

        // its pad (all zero if it is off)
        cpad[i] = C->on ? (pad_t){ C->x, C->y, C->held, C->press_acc, C->rel_acc } : (pad_t){ 0 };

        // start collecting again
        C->press_acc = 0; C->rel_acc = 0;
    }

    // let the callbacks run again
    cyw43_arch_lwip_end();

    // the menu pad: buttons of all controllers together, the stick pushed furthest
    mpad = (pad_t){ 0 };

    // each controller
    for (int i = 0; i < NCTL; i++) {

        // buttons from everyone
        mpad.held |= cpad[i].held; mpad.press |= cpad[i].press; mpad.rel |= cpad[i].rel;

        // the strongest stick push wins
        if (fabsf(cpad[i].x) + fabsf(cpad[i].y) > fabsf(mpad.x) + fabsf(mpad.y)) { mpad.x = cpad[i].x; mpad.y = cpad[i].y; }
    }

    // each player's pad (computer players get nothing; their AI fills their pad later)
    for (int p = 0; p < 4; p++) ppad[p] = (p < nhum && plr_ctl[p] >= 0) ? cpad[plr_ctl[p]] : (pad_t){ 0 };
}

// stick "flicks" for menus: -1/+1 once per push left/right (repeats every 0.35 s while held)
// who: 0-3 = a player's own cursor, 4 = the shared menu pad
static int dir_x(const pad_t *p, int who) {

    // last direction and the time it may repeat, for each of the 5 users
    static int last[5], repeat[5];

    // which way the stick is pushed (with a margin so it doesn't flicker)
    int d = (p->x > 0.6f) ? 1 : (p->x < -0.6f) ? -1 : 0;

    // centerd: reset
    if (d == 0) { last[who] = 0; repeat[who] = 0; return 0; }

    // a new push: act at once, then wait before repeating
    if (d != last[who]) { last[who] = d; repeat[who] = 21; return d; }

    // held: repeat every 21 steps (0.35 s)
    if (--repeat[who] <= 0) { repeat[who] = 21; return d; }

    // nothing this step
    return 0;
}

// the shared menu: left / right
static int menu_dir_x(void) {
    // anyone's stick
    return dir_x(&mpad, 4);
}

// the shared menu: up (+1) / down (-1), once per push (repeats every 0.35 s while held)
static int menu_dir_y(void) {

    // last direction and the step count until it may repeat
    static int last = 0, repeat = 0;

    // which way anyone's stick is pushed (up is positive)
    int d = (mpad.y > 0.6f) ? 1 : (mpad.y < -0.6f) ? -1 : 0;

    // centerd: reset
    if (d == 0) { last = 0; repeat = 0; return 0; }

    // a new push: act at once, then wait before repeating
    if (d != last) { last = d; repeat = 21; return d; }

    // held: repeat every 21 steps
    if (--repeat <= 0) { repeat = 21; return d; }

    // nothing this step
    return 0;
}

// OK pressed on this pad? 
static bool pad_ok(const pad_t *p) {
    // GP18
    return (p->press & BT_18) != 0;
}

// BACK pressed on this pad? 
static bool pad_back(const pad_t *p) {
    // the shield button (menus only, so it never clashes with shielding)
    return (p->press & BT_17) != 0;
}

// OK on any controller
static bool menu_ok(void) {
    // the merged pad
    return pad_ok(&mpad);
}

// BACK on any controller
static bool menu_back(void) {
    // the merged pad
    return pad_back(&mpad);
}

// sends every controller's state to the page, 10 times a second
static void send_controllers(void) {

    // text "on,type,player,x,y,held,packets,ip;..." for the 3 slots
    char q[300]; int n = 0;

    // each slot
    for (int i = 0; i < NCTL; i++) {
        // the controller
        ctl_t *C = &ctls[i];

        // add it
        n += snprintf(q + n, sizeof q - n, "%s%d,%d,%d,%d,%d,%d,%lu,%s", i ? ";" : "", C->on, C->type, C->player, (int)(C->x * 100), (int)(C->y * 100), C->held, (unsigned long)C->pkts, C->on ? ipaddr_ntoa(&C->ip) : "-");
    }

    // send it (skipped if the link is busy; the next one is 0.1 s away)
    send_frame("cs", "\"t\":%llu,\"c\":\"%s\"", (unsigned long long)time_us_64(), q);
}

// ====================== PER-PERSON CHOICES (vehicle / fighter select screens) ===================================

// each person's vehicle or fighter (0-4)
static int pick[4] = { 0, 1, 2, 3 };

// each person has pressed OK on their choice
static bool ready[4];

// opens a "choose your vehicle / fighter" screen: nobody ready yet
static void picks_start(int sub) {

    // the screen
    g_sub = sub;

    // cursor not used on this screen (each person has their own)
    g_cursor = 0;

    // nobody ready
    for (int p = 0; p < 4; p++) ready[p] = false;
}

// one step of the choose screen with n options: each person moves their own cursor
// returns 1 when everyone is ready, -1 when player 1 presses BACK while not ready, else 0
static int picks_update(int n) {
    
    // each person
    for (int p = 0; p < nhum; p++) {

        // their pad
        const pad_t *P = &ppad[p];

        // their own left / right flick
        int d = dir_x(P, p);

        // not ready yet: the stick moves their cursor
        if (!ready[p] && d) pick[p] = (pick[p] + d + n) % n;

        // OK: ready
        if (pad_ok(P)) ready[p] = true;

        // BACK: un-ready, or (player 1, not ready) leave this screen
        else if (pad_back(P)) { if (ready[p]) ready[p] = false; else if (p == 0) return -1; }
    }

    // everyone ready?
    for (int p = 0; p < nhum; p++) if (!ready[p]) return 0;

    // yes
    return 1;
}


// ====================== GAME 1: PICO KART (vehicles, courses, track geometry) ===================================

// one vehicle: name and stats from 1 (low) to 5 (high)
typedef struct { const char *name; uint8_t speed, accel, weight, handling, grip, offroad; } vehicle_t;

// the five vehicles on the "choose your vehicle" screen
static const vehicle_t VEHICLES[5] = {
    { "Standard",  3, 3, 3, 3, 3, 3 },
    { "Speedster", 5, 2, 2, 2, 3, 2 },
    { "Buggy",     2, 4, 3, 3, 4, 5 },
    { "Hauler",    4, 1, 5, 2, 4, 3 },
    { "Scooter",   2, 5, 1, 5, 2, 3 },
};

// control points of course 0, Meadow Loop (grass, easy, short), in meters
static const int16_t CP_GRASS[][2] = { {0,0},{110,0},{165,25},{180,85},{150,135},{90,145},{45,115},{0,140},{-60,130},{-90,80},{-70,25} };

// control points of course 1, Frost Pass (snow and ice, medium, long)
static const int16_t CP_SNOW[][2] = { {0,0},{140,0},{200,30},{215,95},{175,130},{120,115},{90,150},{120,200},{80,245},{10,240},{-40,200},{-30,140},{-80,110},{-110,60},{-80,15} };

// control points of course 2, Dune Canyon (desert, hard, longest)
static const int16_t CP_DESERT[][2] = { {0,0},{150,0},{215,25},{230,80},{190,110},{130,95},{95,125},{140,165},{210,175},{240,225},{200,275},{120,280},{70,240},{30,270},{-40,280},{-90,240},{-70,190},{-20,170},{-30,120},{-90,95},{-110,45},{-70,10} };

// one course: name, look, road width, size, grip, off-road slowdown, how good the computer drivers are, control points
typedef struct { const char *name; uint8_t theme; float width, scale, grip, offroad, ai_skill; int ncp; const int16_t (*cp)[2]; } course_t;

// the three courses (theme: 0 grass, 1 snow, 2 desert)
static const course_t COURSES[3] = {
    { "Meadow Loop", 0, 16.0f, 1.00f, 1.00f, 0.55f, 0.93f, 11, CP_GRASS },
    { "Frost Pass",  1, 15.0f, 0.92f, 0.42f, 0.50f, 0.96f, 15, CP_SNOW },
    { "Dune Canyon", 2, 13.0f, 0.85f, 0.85f, 0.38f, 0.99f, 22, CP_DESERT },
};

// most center-line points a track may have (about one every 2 m)
#define TRK_MAX 800

// the center line of the course being raced: points, unit direction, and the left-pointing normal
static float trk_x[TRK_MAX], trk_y[TRK_MAX], trk_dx[TRK_MAX], trk_dy[TRK_MAX];

// how many center-line points
static int trk_n = 0;

// half the road width (m); past it is off-road, and past hw + KART_RUNOFF is the wall
static float trk_hw = 8.0f;

// width of the off-road strip between the road edge and the wall (m)
#define KART_RUNOFF 4.5f

// builds a smooth closed center line (Catmull-Rom spline through the control points, a point every ~2 m)
static int track_build(int c, float *xs, float *ys, int max) {
    
    // the course
    const course_t *C = &COURSES[c];

    // points written
    int n = 0;

    // each segment between control point i and i+1
    for (int i = 0; i < C->ncp; i++) {

        // the four control points around this segment (wrapping round the loop)
        const int16_t *p0 = C->cp[(i + C->ncp - 1) % C->ncp], *p1 = C->cp[i], *p2 = C->cp[(i + 1) % C->ncp], *p3 = C->cp[(i + 2) % C->ncp];

        // segment length decides how many points it gets
        float seg = sqrtf((float)((p2[0] - p1[0]) * (p2[0] - p1[0]) + (p2[1] - p1[1]) * (p2[1] - p1[1]))) * C->scale;

        // about one point every 2 m (at least 2)
        int m = (int)(seg / 2.0f); if (m < 2) m = 2;

        // each point along the segment
        for (int k = 0; k < m && n < max; k++) {
            // position along the segment (0..1) and its powers
            float t = (float)k / m, t2 = t * t, t3 = t2 * t;

            // catmull-rom formula for x (scaled)
            xs[n] = C->scale * 0.5f * (2 * p1[0] + (-p0[0] + p2[0]) * t + (2 * p0[0] - 5 * p1[0] + 4 * p2[0] - p3[0]) * t2 + (-p0[0] + 3 * p1[0] - 3 * p2[0] + p3[0]) * t3);

            // and for y
            ys[n] = C->scale * 0.5f * (2 * p1[1] + (-p0[1] + p2[1]) * t + (2 * p0[1] - 5 * p1[1] + 4 * p2[1] - p3[1]) * t2 + (-p0[1] + 3 * p1[1] - 3 * p2[1] + p3[1]) * t3);

            // next point
            n++;
        }
    }

    // number of points
    return n;
}

// sets up course c for racing: center line, directions, road width
static void track_load(int c) {

    // the smooth center line
    trk_n = track_build(c, trk_x, trk_y, TRK_MAX);

    // half the road width
    trk_hw = COURSES[c].width * 0.5f;

    // unit direction at each point (from the point before to the point after)
    for (int i = 0; i < trk_n; i++) {

        // neighbors (wrapping round)
        int a = (i + trk_n - 1) % trk_n, b = (i + 1) % trk_n;

        // direction
        float dx = trk_x[b] - trk_x[a], dy = trk_y[b] - trk_y[a], l = sqrtf(dx * dx + dy * dy);

        // made unit length
        trk_dx[i] = dx / l; trk_dy[i] = dy / l;
    }
}

// finds the center-line point nearest to (x, y), searching around a starting guess
static int track_nearest(float x, float y, int guess, int span) {

    // best so far
    int best = guess; float bd = 1e30f;

    // look either side of the guess
    for (int k = -span; k <= span; k++) {

        // index, wrapped
        int i = (guess + k + trk_n) % trk_n;

        // squared distance
        float dx = x - trk_x[i], dy = y - trk_y[i], d = dx * dx + dy * dy;

        // closer: keep it
        if (d < bd) { bd = d; best = i; }
    }

    // nearest point
    return best;
}

// signed sideways distance from the center line at point i (+ = left of the driving direction)
static float track_side(float x, float y, int i) {
    // left normal is (-dy, dx)
    return (x - trk_x[i]) * (-trk_dy[i]) + (y - trk_y[i]) * trk_dx[i];
}


// ====================== GAME 1: PICO KART (karts, items, physics) ===================================

// racers: the player is kart 0, computer drivers are 1-3
#define NKART 4

// item kinds a kart can carry
#define IT_NONE     0

// banana: tap = toss forward, hold = shield behind, let go = drop behind
#define IT_BANANA   1

// green shell: tap = fire forward, hold = shield behind, let go = fire backward
#define IT_GREEN    2

// red shell: tap = fire forward, honing on the kart ahead; hold = shield, let go = fire backward
#define IT_RED      3

// mushroom: a speed boost
#define IT_MUSH     4

// one kart
typedef struct {

    // position (m) and velocity (m/s)
    float x, y, vx, vy;

    // heading (rad) and forward speed (m/s)
    float hd, fwd;

    // vehicle number and its physics, worked out from the stats
    int veh; float vmax, acc, turn, grip, weight, offk;

    // nearest center-line point, laps crossed, total progress (for the places), place (1-4)
    int idx, lap, prog, place;

    // finished? and the race time it finished (ms)
    bool done; uint32_t done_ms;

    // seconds left of: spinning out, boost, invincibility after a hit
    float spin, boost, inv;

    // drifting: 0 no, -1 left, +1 right; and the mini-turbo charge (s)
    int drift; float charge;

    // the item carried, the roulette time left (s), the held-behind object (-1 none), how long the item button is held (s)
    int item; float roulette; int held; float hold_t;

    // off the road right now?
    bool offroad;

    // computer drivers: racing-line offset (m), skill, item timer (s), speed wanted right now (m/s)
    float ai_off, ai_skill, ai_item_t, ai_want;
} kart_t;


// the four karts
static kart_t karts[NKART];

// course chosen on the select screen (each person's vehicle is in pick[])
static int kart_course = 0;

// race clock (s): negative during the 3-2-1 countdown
static float race_t = 0.0f;

// time (s) the last person finished, or -1
static float player_done_t = -1.0f;


// thrown or dropped items on the track
#define NOBJ 24

// one item on the track: kind, position, velocity, owner, life (s), bounces left, target kart, held behind its owner?
typedef struct { int type; float x, y, vx, vy; int owner; float life; int bounces; int target; bool held; float safe; int idx; } kobj_t;

// the items on the track (type 0 = empty slot)
static kobj_t kobj[NOBJ];


// item boxes: 3 rows of 4 across the road
#define NBOX 12

// item box positions (m)
static float box_x[NBOX], box_y[NBOX];

// time (s) until each box comes back after being picked up (0 = there)
static float box_off[NBOX];


// chart-style streaming of the track to the page: -1 header next, 0..n next point, -2 done
static int trk_stream_i = -2;

// colors of the racers (sent to the page): blue, red, green, yellow
static const char *KART_COL[NKART] = { "#3d8bff", "#ff4d5e", "#3ddc84", "#ffc83d" };

// names of the racers: people are P1-P3, computer drivers keep their own names
static const char *KART_NAME[NKART] = { "P1", "Blaze", "Fern", "Sunny" };


// a racer's name (people take P1, P2, P3)
static const char *kart_name(int k) {

    // the names people get
    static const char *PN[3] = { "P1", "P2", "P3" };

    // a person, or a computer driver
    return k < nhum ? PN[k] : KART_NAME[k];
}


// true once every person has crossed the finish line
static bool kart_people_done(void) {

    // each person
    for (int k = 0; k < nhum; k++) if (!karts[k].done) return false;

    // all done
    return true;
}

// progress of the person furthest ahead 
static int kart_lead_prog(void) {

    // the best so far
    int best = karts[0].prog;

    // each other person
    for (int k = 1; k < nhum; k++) if (karts[k].prog > best) best = karts[k].prog;

    // furthest ahead
    return best;
}

// works out a kart's physics from its vehicle's stats
static void kart_stats(kart_t *k, int v) {

    // the vehicle
    const vehicle_t *V = &VEHICLES[v];

    // remember which
    k->veh = v;

    // top speed: 25..33 m/s
    k->vmax = 23.0f + 2.0f * V->speed;

    // acceleration: 7..16 m/s²
    k->acc = 5.0f + 2.2f * V->accel;

    // steering rate: 1.6..2.5 rad/s
    k->turn = 1.35f + 0.22f * V->handling;

    // how fast sideways sliding dies away: 4.4..10 per second
    k->grip = 3.0f + 1.4f * V->grip;

    // mass factor for bumps and hits: 0.8..1.6
    k->weight = 0.6f + 0.2f * V->weight;

    // off-road: each point above 3 keeps 6 % more speed on the grass, snow or sand
    k->offk = 0.06f * (V->offroad - 3);
}

// adds an item to the track; returns its slot or -1
static int kobj_add(int type, float x, float y, float vx, float vy, int owner) {

    // look for an empty slot
    for (int i = 0; i < NOBJ; i++) {

        // busy
        if (kobj[i].type) continue;

        // fill it
        kobj[i] = (kobj_t){ type, x, y, vx, vy, owner, 8.0f, 4, -1, false, 0.4f, karts[owner].idx };

        // slot used
        return i;
    }

    // track full
    return -1;
}

// picks an item from the roulette: front-runners get bananas, the back of the pack gets better items
static int kart_roulette_item(int place) {

    // weights by place for banana, green, red, mushroom
    static const uint8_t W[4][4] = { { 50, 35, 5, 10 }, { 30, 35, 20, 15 }, { 15, 25, 30, 30 }, { 5, 15, 30, 50 } };

    // the row for this place
    const uint8_t *w = W[(place < 1 ? 1 : place > 4 ? 4 : place) - 1];

    // a random number up to the total weight (100)
    int r = rnd(100);

    // walk the weights
    for (int i = 0; i < 4; i++) { if (r < w[i]) return i + 1; r -= w[i]; }

    // fallback
    return IT_BANANA;
}

// the kart in the place just ahead of kart k (its red shell target), or -1
static int kart_ahead(int k) {

    // first place has nobody ahead
    if (karts[k].place <= 1) return -1;

    // find who is one place ahead
    for (int j = 0; j < NKART; j++) if (karts[j].place == karts[k].place - 1) return j;

    // none
    return -1;
}

// uses the item: tap (forward) or after holding it behind (backward)
static void kart_use_item(int k, bool backward) {

    // the kart
    kart_t *K = &karts[k];

    // forward direction
    float fx = cosf(K->hd), fy = sinf(K->hd);

    // the item
    int it = K->item;

    // nothing to use
    if (it == IT_NONE) return;

    // it was being held behind: release that object
    if (K->held >= 0) {

        // the object
        kobj_t *o = &kobj[K->held];

        // not held any more
        o->held = false;

        // banana: stays where it is
        if (o->type == IT_BANANA) { o->vx = 0; o->vy = 0; }

        // shells: fire backward (red shells don't home when fired backward)
        else { o->vx = K->vx - fx * 38.0f; o->vy = K->vy - fy * 38.0f; o->target = -1; }

        // owner is safe from it for a moment
        o->safe = 0.4f;

        // no longer held
        K->held = -1;
    }

    // mushroom: boost
    else if (it == IT_MUSH) { K->boost = 1.3f; q_event("ke", "\"e\":5,\"k\":%d,\"l\":3", k); }

    // banana tossed forward: lands ahead and stays
    else if (it == IT_BANANA) kobj_add(IT_BANANA, K->x + fx * 3.0f, K->y + fy * 3.0f, K->vx + fx * 12.0f, K->vy + fy * 12.0f, k);

    // green shell fired forward
    else if (it == IT_GREEN) kobj_add(IT_GREEN, K->x + fx * 2.5f, K->y + fy * 2.5f, K->vx * 0.3f + fx * 40.0f, K->vy * 0.3f + fy * 40.0f, k);

    // red shell fired forward, homing on the kart ahead
    else if (it == IT_RED) { int o = kobj_add(IT_RED, K->x + fx * 2.5f, K->y + fy * 2.5f, fx * 40.0f, fy * 40.0f, k); if (o >= 0) kobj[o].target = kart_ahead(k); }


    // the item is used up
    K->item = IT_NONE;

    // tell the page (for the sound)
    if (it != IT_MUSH) q_event("ke", "\"e\":3,\"k\":%d,\"it\":%d", k, it);

    // backward use is told apart only by its sound on the page
    (void)backward;
}

// starts holding the item behind the kart as a shield (bananas and shells only)
static void kart_hold_item(int k) {

    // the kart
    kart_t *K = &karts[k];

    // only these can be held
    if (K->held >= 0 || (K->item != IT_BANANA && K->item != IT_GREEN && K->item != IT_RED)) return;

    // put it on the track, marked as held
    int o = kobj_add(K->item, K->x, K->y, 0, 0, k);

    // track full: nothing to hold
    if (o < 0) return;

    // it follows the kart
    kobj[o].held = true;

    // remember it
    K->held = o;
}

// a kart is hit: it spins out (unless still protected from the last hit)
static void kart_hit(int k) {

    // the kart
    kart_t *K = &karts[k];

    // protected
    if (K->inv > 0.0f) return;

    // spin for 1.1 s, protected for 2 s
    K->spin = 1.1f; K->inv = 2.0f;

    // lose the boost, the drift and the charge
    K->boost = 0; K->drift = 0; K->charge = 0;

    // an item held behind is dropped
    if (K->held >= 0) { kobj[K->held].type = 0; K->held = -1; K->item = IT_NONE; }

    // tell the page
    q_event("ke", "\"e\":4,\"k\":%d", k);
}

// places the four karts on the starting grid and resets the race
static void kart_race_start(void) {

    // new random numbers for the AI and the items
    rng_seed();

    // build the course
    track_load(kart_course);

    // clear the track items
    memset(kobj, 0, sizeof kobj);

    // item boxes: rows at 22 %, 55 % and 82 % of the lap, 4 across
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) {

        // center-line point of this row
        int i = (int)(trk_n * (r == 0 ? 0.22f : r == 1 ? 0.55f : 0.82f));

        // across the road: -0.6, -0.2, +0.2, +0.6 of the half-width
        float s = (-0.6f + 0.4f * c) * trk_hw;

        // position
        box_x[r * 4 + c] = trk_x[i] - trk_dy[i] * s; box_y[r * 4 + c] = trk_y[i] + trk_dx[i] * s;

        // ready
        box_off[r * 4 + c] = 0.0f;
    }

    // computer drivers get different vehicles than the player's (picked at random)
    int vb = rnd(5);

    // each kart
    for (int k = 0; k < NKART; k++) {

        // the kart
        kart_t *K = &karts[k];

        // clear it
        memset(K, 0, sizeof *K);

        // grid: two lanes, player 1 starts at the back right
        static const int ROW[NKART] = { 9, 3, 3, 9 };

        // which lane (+ left, - right)
        static const float LANE[NKART] = { -0.4f, 0.4f, -0.4f, 0.4f };

        // center-line point of the grid slot (just before the start line)
        int i = trk_n - ROW[k];

        // position
        K->x = trk_x[i] - trk_dy[i] * LANE[k] * trk_hw; K->y = trk_y[i] + trk_dx[i] * LANE[k] * trk_hw;

        // facing along the track
        K->hd = atan2f(trk_dy[i], trk_dx[i]);

        // nearest point and laps (lap 0 = still before the start line)
        K->idx = i; K->lap = 0;

        // vehicle
        kart_stats(K, k < nhum ? pick[k] : (vb + k) % 5);

        // nothing held
        K->held = -1;

        // computer drivers: a racing line, a skill and some randomness
        K->ai_off = (rndf() - 0.5f) * trk_hw * 0.8f; K->ai_skill = COURSES[kart_course].ai_skill * (0.96f + 0.05f * k / 3.0f); K->ai_item_t = 0;
    }


    // countdown: 3 s before GO
    race_t = -3.0f;

    // nobody has finished
    player_done_t = -1.0f;

    // stream the track to the page
    trk_stream_i = -1;

    // racing
    g_sub = KS_RACE;

    // tell the serial monitor
    printf("# KART: %s, %d points, %d people\n", COURSES[kart_course].name, trk_n, nhum);
}

// sends the course and racers (header), then the center line in pieces of 60 points
static void kart_stream(void) {

    // nothing to send
    if (trk_stream_i == -2 || g_sub != KS_RACE) return;

    // header first
    if (trk_stream_i == -1) {

        // item boxes as text "x,y;..." (decimeters)
        char bx[300]; int n = 0;

        // each box
        for (int b = 0; b < NBOX; b++) n += snprintf(bx + n, sizeof bx - n, "%s%d,%d", b ? ";" : "", (int)(box_x[b] * 10), (int)(box_y[b] * 10));

        // course, look, points, width, laps, boxes, each racer's vehicle
        if (!q_event("kt0", "\"c\":%d,\"hum\":%d,\"th\":%d,\"n\":%d,\"w\":%d,\"laps\":%d,\"bx\":\"%s\",\"v\":\"%d,%d,%d,%d\",\"col\":\"%s,%s,%s,%s\",\"nm\":\"%s,%s,%s,%s\"",
                     kart_course, nhum, COURSES[kart_course].theme, trk_n, (int)(trk_hw * 20), KART_LAPS, bx, karts[0].veh, karts[1].veh, karts[2].veh, karts[3].veh,
                     KART_COL[0], KART_COL[1], KART_COL[2], KART_COL[3], kart_name(0), kart_name(1), kart_name(2), kart_name(3))) return;

        // next: the points
        trk_stream_i = 0;
    }

    // points in pieces of 60 while the outbox has room
    while (trk_stream_i < trk_n && outq_len < 3000) {

        // text of this piece
        char q[1000]; int n = 0;

        // first point of the piece
        int i0 = trk_stream_i;

        // up to 60 points (decimeters)
        for (int i = i0; i < trk_n && i < i0 + 60; i++) n += snprintf(q + n, sizeof q - n, "%s%d,%d", i > i0 ? ";" : "", (int)(trk_x[i] * 10), (int)(trk_y[i] * 10));

        // queue it (try again next loop if there is no room)
        if (!q_event("kt", "\"i\":%d,\"q\":\"%s\"", i0, q)) return;

        // move on
        trk_stream_i = (i0 + 60 < trk_n) ? i0 + 60 : trk_n;
    }

    // all sent
    if (trk_stream_i >= trk_n) trk_stream_i = -2;
}


// the computer driver's "controller" for one step: steering, brake, item button
static void kart_ai(int k, pad_t *p) {

    // the kart
    kart_t *K = &karts[k];

    // start from nothing pressed
    memset(p, 0, sizeof *p);

    // look ahead along the center line: further when faster (points are ~2 m apart)
    int la = 5 + (int)(fabsf(K->fwd) * 0.35f), ti = (K->idx + la) % trk_n;

    // slowly wander the racing line, staying on the road
    K->ai_off = clampf(K->ai_off + (rndf() - 0.5f) * 0.3f, -0.55f * trk_hw, 0.55f * trk_hw);

    // target point: the center line ahead, moved sideways onto this driver's line
    float tx = trk_x[ti] - trk_dy[ti] * K->ai_off, ty = trk_y[ti] + trk_dx[ti] * K->ai_off;

    // angle from the kart's heading to the target
    float err = wrap_pi(atan2f(ty - K->y, tx - K->x) - K->hd);

    // steer toward it (right = positive x on the stick = turning clockwise = negative angle)
    p->x = clampf(-err * 2.2f, -1.0f, 1.0f);

    // how sharp the road gets further ahead: slow down for hairpins (more on ice)
    int fi = (K->idx + 2 * la) % trk_n;

    // turn angle between here and there
    float bend = fabsf(wrap_pi(atan2f(trk_dy[fi], trk_dx[fi]) - atan2f(trk_dy[K->idx], trk_dx[K->idx])));

    // wanted speed
    float want = K->vmax * K->ai_skill * clampf(1.0f - bend * (COURSES[kart_course].grip < 0.6f ? 0.45f : 0.3f), 0.6f, 1.0f);

    // rubber band: far ahead of the leading person = ease off, far behind = push a bit harder
    float gap = (float)(K->prog - kart_lead_prog()) * 2.0f;

    // ahead by more than 80 m
    if (gap > 80.0f) want *= 0.93f;

    // behind by more than 80 m
    else if (gap < -80.0f) want *= 1.06f;

    // remember it: kart_step won't drive faster than this
    K->ai_want = want;

    // brake (stick down) if much too fast for the bend
    if (K->fwd > want + 3.0f) p->y = -1.0f;

    // items: wait a random moment after getting one, then decide
    if (K->item != IT_NONE && K->roulette <= 0.0f) {
        // count down
        K->ai_item_t -= DT;

        // not yet
        if (K->ai_item_t > 0.0f) return;

        // anyone close ahead in front of the nose? (for shells)
        bool target = false;

        // check the others
        for (int j = 0; j < NKART; j++) {
            // not itself
            if (j == k) continue;

            // vector to them
            float dx = karts[j].x - K->x, dy = karts[j].y - K->y, d = sqrtf(dx * dx + dy * dy);

            // within 45 m and within 12° of straight ahead
            if (d < 45.0f && fabsf(wrap_pi(atan2f(dy, dx) - K->hd)) < 0.21f) target = true;
        }

        // mushroom on a fairly straight bit: use it
        if (K->item == IT_MUSH && bend < 0.4f) p->press |= BT_18;

        // red shell with someone ahead in the race, or green shell with a target in front: fire (tap)
        else if ((K->item == IT_RED && K->place > 1) || (K->item == IT_GREEN && target)) p->press |= BT_18;

        // otherwise hold it behind as a shield for a while, then let go
        else if (K->held < 0) kart_hold_item(k);

        // held long enough: drop it / fire it backward
        else if (K->ai_item_t < -4.0f) kart_use_item(k, true);
    }
}


// one physics step for kart k with controller p (player or computer)
static void kart_step(int k, const pad_t *p, bool is_ai) {
    
    // the kart
    kart_t *K = &karts[k];

    // forward and left directions
    float fx = cosf(K->hd), fy = sinf(K->hd), lx = -fy, ly = fx;

    // split the velocity into forward and sideways parts
    float f = K->vx * fx + K->vy * fy, l = K->vx * lx + K->vy * ly;

    // where on the track: nearest center-line point and sideways distance
    int prev = K->idx;

    // search near the last point
    K->idx = track_nearest(K->x, K->y, K->idx, 20);

    // sideways distance from the center line
    float side = track_side(K->x, K->y, K->idx);

    // off the road?
    K->offroad = fabsf(side) > trk_hw;

    // laps: crossing the start line forward or backward
    if (prev > trk_n * 3 / 4 && K->idx < trk_n / 4) K->lap++;

    // driving back over the line
    else if (prev < trk_n / 4 && K->idx > trk_n * 3 / 4) K->lap--;

    // progress for the places
    K->prog = K->lap * trk_n + K->idx;

    // the course
    const course_t *C = &COURSES[kart_course];

    // steering input (none while spinning, before GO, or after finishing for the player)
    float steer = (K->spin > 0.0f || race_t < 0.0f) ? 0.0f : p->x;

    // top speed right now
    float top = K->vmax;

    // off-road slows the kart down
    if (K->offroad) top *= clampf(C->offroad + K->offk, 0.25f, 0.9f);

    // computer drivers hold back to their wanted speed
    if (is_ai) top = fminf(top, K->ai_want);

    // boosts add 35 %
    if (K->boost > 0.0f) top *= 1.35f;

    // brake / reverse with the stick pulled down
    bool brake = p->y < -0.55f;

    // the speed the engine is trying to reach
    float target = (race_t < 0.0f || K->spin > 0.0f) ? 0.0f : brake ? -6.0f : top;

    // accelerate (boost doubles it), brake hard, or roll down when over the limit
    f = approach(f, target, (f < target ? K->acc * (K->boost > 0.0f ? 2.0f : 1.0f) * (1.0f - 0.5f * clampf(f / K->vmax, 0.0f, 1.0f)) : (brake || K->spin > 0.0f ? 22.0f : 9.0f)) * DT);

    // ---- drifting (player: hold GP16 and steer; computer drivers don't drift) ----
    if (!is_ai) {
        // start a drift: button held, stick pushed to a side, going fast enough
        if (K->drift == 0 && (p->held & BT_16) && fabsf(steer) > 0.35f && f > 10.0f && K->spin <= 0.0f) { K->drift = steer > 0 ? 1 : -1; K->charge = 0.0f; }

        // let go of the button (or too slow, or hit): end the drift and fire the mini-turbo
        if (K->drift != 0 && (!(p->held & BT_16) || f < 6.0f || K->spin > 0.0f)) {
            // charge level: 1 = blue sparks (1 s), 2 = orange sparks (2 s)
            int lvl = K->charge >= 2.0f ? 2 : K->charge >= 1.0f ? 1 : 0;

            // boost for the level reached (only if the drift ended by letting go)
            if (lvl && K->spin <= 0.0f && f >= 6.0f) { K->boost = lvl == 2 ? 1.2f : 0.6f; q_event("ke", "\"e\":5,\"k\":%d,\"l\":%d", k, lvl); }

            // drift over
            K->drift = 0; K->charge = 0.0f;
        }
    }

    // steering: turning slows with speed below 10 m/s; drifting always turns into the drift
    float turn;

    // drifting: between a wide and a tight arc, depending on the stick
    if (K->drift != 0) {
        // the stick toward the drift tightens it, away from it widens it
        turn = K->turn * 1.1f * (0.55f * K->drift + 0.45f * steer);

        // charge the mini-turbo faster when steering into the drift
        K->charge += DT * (0.6f + 0.6f * clampf(steer * K->drift, 0.0f, 1.0f));
    }

    // normal steering
    else turn = K->turn * steer * clampf(fabsf(f) / 10.0f, 0.0f, 1.0f) * signf(f);

    // turn (right = clockwise = heading goes down)
    K->hd = wrap_pi(K->hd - turn * DT);

    // sideways sliding dies away by the grip (less on ice, much less while drifting)
    l *= expf(-K->grip * C->grip * (K->drift ? 0.35f : 1.0f) * DT);

    // spinning: the kart rotates and the speed bleeds off
    if (K->spin > 0.0f) K->hd = wrap_pi(K->hd + 11.0f * DT);

    // directions after turning
    fx = cosf(K->hd); fy = sinf(K->hd); lx = -fy; ly = fx;

    // rebuild the velocity
    K->vx = f * fx + l * lx; K->vy = f * fy + l * ly;

    // forward speed (for the page and the AI)
    K->fwd = f;

    // move
    K->x += K->vx * DT; K->y += K->vy * DT;

    // the wall at the edge of the off-road strip: push back and bounce
    side = track_side(K->x, K->y, K->idx);

    // past the wall
    if (fabsf(side) > trk_hw + KART_RUNOFF) {

        // how far past
        float over = fabsf(side) - (trk_hw + KART_RUNOFF), s = signf(side);

        // left normal at this point
        float nx = -trk_dy[K->idx], ny = trk_dx[K->idx];

        // push back inside
        K->x -= nx * s * over; K->y -= ny * s * over;

        // velocity into the wall
        float vn = (K->vx * nx + K->vy * ny) * s;

        // bounce it back at half speed, and lose a little speed overall
        if (vn > 0.0f) { K->vx -= nx * s * vn * 1.5f; K->vy -= ny * s * vn * 1.5f; K->vx *= 0.92f; K->vy *= 0.92f; if (vn > 6.0f) q_event("ke", "\"e\":9,\"k\":%d", k); }
    }

    // timers count down
    K->spin = fmaxf(0.0f, K->spin - DT); K->boost = fmaxf(0.0f, K->boost - DT); K->inv = fmaxf(0.0f, K->inv - DT);

    // roulette finishing: the item appears
    if (K->roulette > 0.0f) { K->roulette -= DT; if (K->roulette <= 0.0f) { K->item = kart_roulette_item(K->place); K->ai_item_t = 0.8f + rndf() * 3.0f; q_event("ke", "\"e\":2,\"k\":%d,\"it\":%d", k, K->item); } }

    // ---- the item button (player): tap = use, hold = shield behind, let go = backward ----
    if (!is_ai && race_t >= 0.0f && K->roulette <= 0.0f && K->item != IT_NONE) {
        
        // pressed: start timing the hold (a mushroom is used at once)
        if (p->press & BT_18) { K->hold_t = 0.0001f; if (K->item == IT_MUSH) { kart_use_item(k, false); K->hold_t = 0.0f; } }

        // still held: after 0.25 s it becomes a shield behind the kart
        else if ((p->held & BT_18) && K->hold_t > 0.0f) { K->hold_t += DT; if (K->hold_t > 0.25f) kart_hold_item(k); }

        // let go: a short tap uses it forward, after holding it goes backward
        if ((p->rel & BT_18) && K->hold_t > 0.0f) { kart_use_item(k, K->held >= 0); K->hold_t = 0.0f; }
    }

    // computer drivers press the item button with a tap
    if (is_ai && (p->press & BT_18)) kart_use_item(k, false);

    // item boxes
    for (int b = 0; b < NBOX; b++) {
        // box gone, or too far
        if (box_off[b] > 0.0f || fabsf(K->x - box_x[b]) > 2.2f || fabsf(K->y - box_y[b]) > 2.2f) continue;

        // picked up: gone for 3 s
        box_off[b] = 3.0f;

        // start the roulette if the kart has no item
        if (K->item == IT_NONE && K->roulette <= 0.0f) K->roulette = 1.2f;

        // tell the page
        q_event("ke", "\"e\":1,\"k\":%d,\"b\":%d", k, b);
    }

    // finishing: crossing the line after the last lap
    if (!K->done && K->lap > KART_LAPS) {
        // done
        K->done = true; K->done_ms = (uint32_t)(race_t * 1000.0f);

        // the last person's finish time
        if (k < nhum && kart_people_done()) player_done_t = race_t;

        // tell the page
        q_event("ke", "\"e\":7,\"k\":%d,\"ms\":%lu", k, (unsigned long)K->done_ms);
    }

    // a new lap (not the finish)
    else if (K->lap > 1 && prev > trk_n * 3 / 4 && K->idx < trk_n / 4 && !K->done) q_event("ke", "\"e\":6,\"k\":%d,\"lap\":%d", k, K->lap);
}


// moves the items on the track and checks what they hit
static void kart_objects_step(void) {

    // each item
    for (int i = 0; i < NOBJ; i++) {

        // the item
        kobj_t *o = &kobj[i];

        // empty slot
        if (!o->type) continue;

        // held behind its owner: stay 2.4 m behind it
        if (o->held) { kart_t *K = &karts[o->owner]; o->x = K->x - cosf(K->hd) * 2.4f; o->y = K->y - sinf(K->hd) * 2.4f; }

        // loose
        else {
            // owner protection wears off
            o->safe = fmaxf(0.0f, o->safe - DT);

            // red shells steer toward their target
            if (o->type == IT_RED && o->target >= 0 && !karts[o->target].done) {
                
                // the target
                kart_t *T = &karts[o->target];

                // current and wanted direction
                float a = atan2f(o->vy, o->vx), w = atan2f(T->y - o->y, T->x - o->x), d = clampf(wrap_pi(w - a), -4.0f * DT, 4.0f * DT);

                // turn at most 4 rad/s, keep the speed
                float sp = sqrtf(o->vx * o->vx + o->vy * o->vy); a += d; o->vx = cosf(a) * sp; o->vy = sinf(a) * sp;
            }

            // bananas slide to a stop
            if (o->type == IT_BANANA) { o->vx *= expf(-5.0f * DT); o->vy *= expf(-5.0f * DT); }

            // move
            o->x += o->vx * DT; o->y += o->vy * DT;

            // where on the track
            o->idx = track_nearest(o->x, o->y, o->idx, 20);

            // sideways distance
            float side = track_side(o->x, o->y, o->idx);

            // shells bounce off the walls a few times
            if (fabsf(side) > trk_hw + KART_RUNOFF) {
                // left normal here
                float nx = -trk_dy[o->idx], ny = trk_dx[o->idx], s = signf(side);

                // velocity into the wall
                float vn = (o->vx * nx + o->vy * ny) * s;

                // reflect it
                if (vn > 0.0f) { o->vx -= 2.0f * vn * nx * s; o->vy -= 2.0f * vn * ny * s; }

                // push back inside
                o->x -= nx * s * (fabsf(side) - trk_hw - KART_RUNOFF); o->y -= ny * s * (fabsf(side) - trk_hw - KART_RUNOFF);

                // one bounce used; out of bounces = gone
                if (o->type != IT_BANANA && --o->bounces < 0) { o->type = 0; continue; }
            }

            // shells only last 8 s
            if (o->type != IT_BANANA && (o->life -= DT) <= 0.0f) { o->type = 0; continue; }
        }

        // hitting karts
        for (int k = 0; k < NKART; k++) {

            // the kart
            kart_t *K = &karts[k];

            // its own held item, or its own fresh throw, can't hit it
            if ((o->held && o->owner == k) || (k == o->owner && o->safe > 0.0f)) continue;

            // close enough?
            if (fabsf(K->x - o->x) > 1.6f || fabsf(K->y - o->y) > 1.6f) continue;

            // a held item hit by another kart: both the item and the holder's shield are used up, the kart spins
            if (o->held) { karts[o->owner].held = -1; karts[o->owner].item = IT_NONE; }

            // spin the kart
            kart_hit(k);

            // the item is gone
            o->type = 0;

            // done with this item
            break;
        }

        // the item may be gone now
        if (!o->type) continue;

        // hitting other items: both are destroyed (this is how a held item shields the kart)
        for (int j = i + 1; j < NOBJ; j++) {

            // the other item
            kobj_t *q = &kobj[j];

            // empty, or both held, or not touching
            if (!q->type || (o->held && q->held) || fabsf(q->x - o->x) > 1.4f || fabsf(q->y - o->y) > 1.4f) continue;

            // a held item that blocks a hit frees its owner's item slot
            if (o->held) { karts[o->owner].held = -1; karts[o->owner].item = IT_NONE; }

            // same for the other one
            if (q->held) { karts[q->owner].held = -1; karts[q->owner].item = IT_NONE; }

            // tell the page (a block)
            q_event("ke", "\"e\":8,\"x\":%d,\"y\":%d", (int)(o->x * 10), (int)(o->y * 10));

            // both gone
            o->type = 0; q->type = 0;

            // done
            break;
        }
    }

    // item boxes come back after 3 s
    for (int b = 0; b < NBOX; b++) box_off[b] = fmaxf(0.0f, box_off[b] - DT);
}


// karts bumping into each other: pushed apart, heavier karts push harder
static void kart_collisions(void) {

    // each pair
    for (int a = 0; a < NKART; a++) for (int b = a + 1; b < NKART; b++) {
        // the two karts
        kart_t *A = &karts[a], *B = &karts[b];

        // distance between them
        float dx = B->x - A->x, dy = B->y - A->y, d = sqrtf(dx * dx + dy * dy);

        // not touching (radius 1.4 m each)
        if (d > 2.8f || d < 0.001f) continue;

        // unit direction from A to B
        float nx = dx / d, ny = dy / d, ov = 2.8f - d;

        // share of the push each gets (by weight)
        float wa = B->weight / (A->weight + B->weight), wb = 1.0f - wa;

        // push apart
        A->x -= nx * ov * wa; A->y -= ny * ov * wa; B->x += nx * ov * wb; B->y += ny * ov * wb;

        // closing speed along the line between them
        float vn = (B->vx - A->vx) * nx + (B->vy - A->vy) * ny;

        // moving toward each other: bounce
        if (vn < 0.0f) { float j = -1.5f * vn; A->vx -= nx * j * wa; A->vy -= ny * j * wa; B->vx += nx * j * wb; B->vy += ny * j * wb; }
    }
}


// works out the places: finished karts by finish time, the others by progress
static void kart_places(void) {
    // each kart counts how many are ahead of it
    for (int a = 0; a < NKART; a++) {
        // starts at 1st
        int p = 1;

        // compare with every other kart
        for (int b = 0; b < NKART; b++) {
            // not itself
            if (a == b) continue;

            // the two karts
            kart_t *A = &karts[a], *B = &karts[b];

            // b is ahead if it finished first, or finished while a didn't, or has more progress
            bool ahead = (B->done && A->done) ? (B->done_ms < A->done_ms || (B->done_ms == A->done_ms && b < a)) : B->done ? true : A->done ? false : (B->prog > A->prog || (B->prog == A->prog && b < a));

            // one more ahead
            if (ahead) p++;
        }

        // the place
        karts[a].place = p;
    }
}


// the results: racers in finishing order, with times (or still racing)
static void kart_send_results(void) {

    // text "kart,time;..." in place order
    char q[200]; int n = 0;

    // each place
    for (int p = 1; p <= NKART; p++) for (int k = 0; k < NKART; k++) if (karts[k].place == p) n += snprintf(q + n, sizeof q - n, "%s%d,%ld", n ? ";" : "", k, karts[k].done ? (long)karts[k].done_ms : -1L);

    // send it
    q_event("kx", "\"c\":%d,\"r\":\"%s\"", kart_course, q);

    // results screen
    g_sub = KS_RESULTS;

    // tell the serial monitor
    printf("# KART results: %s\n", q);
}


// one game step of a race (60 per second)
static void kart_race_step(void) {
    // the race clock
    race_t += DT;

    // a "GO" event when the countdown ends
    if (race_t >= 0.0f && race_t - DT < 0.0f) q_event("ke", "\"e\":10");

    // each kart: a person's pad, or a computer driver's
    for (int k = 0; k < NKART; k++) {
        // finished karts are driven by the computer (slowly, out of the way)
        pad_t ai;

        // a person (until they finish)
        if (k < nhum && !karts[k].done) kart_step(k, &ppad[k], false);

        // computer drivers
        else { kart_ai(k, &ai); kart_step(k, &ai, true); }
    }

    // items, bumps, places
    kart_objects_step();

    // bumps
    kart_collisions();

    // places
    kart_places();

    // everyone done, or 20 s after the player finished, or a 10-minute safety limit: results
    bool all = true;

    // check every kart
    for (int k = 0; k < NKART; k++) if (!karts[k].done) all = false;

    // time to show the results
    if (all || (player_done_t >= 0.0f && race_t - player_done_t > 20.0f) || race_t > 600.0f) kart_send_results();
}


// sends one race frame: every kart, every item on the track, the boxes
static void kart_send_frame(void) {

    // karts as text
    char ks[400]; int n = 0;

    // each kart: x, y (cm), heading (mrad), speed (cm/s), flags, item, lap, place, drift charge (cs), spin (ms)
    for (int k = 0; k < NKART; k++) {
        // the kart
        kart_t *K = &karts[k];

        // flags: 1 boost, 2 spin, 4 off-road, 8 done, 16 roulette, 32 drifting, 64 drift right, 128 item held behind
        int fl = (K->boost > 0) | (K->spin > 0) << 1 | K->offroad << 2 | K->done << 3 | (K->roulette > 0) << 4 | (K->drift != 0) << 5 | (K->drift > 0) << 6 | (K->held >= 0) << 7;

        // add it
        n += snprintf(ks + n, sizeof ks - n, "%s%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", k ? ";" : "", (int)(K->x * 100), (int)(K->y * 100), (int)(K->hd * 1000), (int)(K->fwd * 100), fl, K->item, K->lap, K->place, (int)(K->charge * 100), (int)(K->spin * 1000));
    }

    // track items as text "type,x,y;..." (dm)
    char os[600]; int m = 0; os[0] = 0;

    // each item in use
    for (int i = 0; i < NOBJ; i++) if (kobj[i].type) m += snprintf(os + m, sizeof os - m, "%s%d,%d,%d", m ? ";" : "", kobj[i].type, (int)(kobj[i].x * 10), (int)(kobj[i].y * 10));

    // boxes present (bit b = box b)
    int bm = 0;

    // each box
    for (int b = 0; b < NBOX; b++) if (box_off[b] <= 0.0f) bm |= 1 << b;

    // send it (skipped if the link is busy)
    send_frame("kf", "\"t\":%llu,\"rt\":%d,\"k\":\"%s\",\"o\":\"%s\",\"bx\":%d", (unsigned long long)time_us_64(), (int)(race_t * 1000), ks, os, bm);
}


// sends the three course outlines for the course select screen (every 6th center-line point)
static void kart_send_previews(void) {

    // room for one outline
    static float px[TRK_MAX], py[TRK_MAX];

    // each course
    for (int c = 0; c < 3; c++) {
        // build its center line
        int n = track_build(c, px, py, TRK_MAX);

        // outline text
        char q[1200]; int m = 0;

        // every 6th point (meters)
        for (int i = 0; i < n; i += 6) m += snprintf(q + m, sizeof q - m, "%s%d,%d", i ? ";" : "", (int)px[i], (int)py[i]);

        // send it with the course name and length
        q_event("kp", "\"c\":%d,\"len\":%d,\"q\":\"%s\"", c, n * 2, q);
    }
}


// a game step while Pico Kart is the active game: menus, race, results
static void kart_update(void) {

    // choose your vehicle: every person moves their own cursor and presses OK when ready
    if (g_sub == KS_VEHICLE) {

        // 1 = everyone is ready, -1 = player 1 pressed BACK while not ready
        int r = picks_update(5);

        // everyone ready: player 1 chooses the course
        if (r > 0) { g_sub = KS_COURSE; g_cursor = kart_course; kart_send_previews(); }

        // back to the lobby
        else if (r < 0) { g_mode = MODE_LOBBY; g_sub = 0; }
    }

    // choose a course (anyone's stick)
    else if (g_sub == KS_COURSE) {

        // left/right moves the cursor
        int d = menu_dir_x();

        // moved
        if (d) g_cursor = (g_cursor + d + 3) % 3;

        // OK: race!
        if (menu_ok()) { kart_course = g_cursor; kart_race_start(); }

        // BACK: vehicles
        else if (menu_back()) picks_start(KS_VEHICLE);
    }

    // racing
    else if (g_sub == KS_RACE) { kart_race_step(); kart_stream(); }

    // results: OK = race again, BACK = vehicles
    else if (g_sub == KS_RESULTS) {

        // race again on the same course
        if (menu_ok()) kart_race_start();

        // back to the vehicles
        else if (menu_back()) picks_start(KS_VEHICLE);
    }
}



// ====================== GAME 2: BRAWL ARENA (fighters and their moves) ===================================

// one attack: timing (s), hitbox (m, from the feet, facing right), damage (%), knockback, launch angle, kind
typedef struct {

    // wind-up, hitbox-active and recovery times (s)
    float startup, active, recovery;

    // hitbox center in front of (ox) and above (oy) the feet, and its radius
    float ox, oy, r;

    // damage added to the victim (%)
    float dmg;

    // knockback at 0 % and how much it grows per 100 % of damage (m/s)
    float kb, growth;

    // launch angle (degrees above horizontal)
    float angle;

    // 0 = close-range hit, 1 = fires a projectile, 2 = dashes forward with the hitbox
    int kind;

    // projectile or dash speed (m/s)
    float speed;
} atk_t;

// one fighter: name, ground and air speed, jump speed, weight (heavier = flies less far), quick and heavy attacks
typedef struct { const char *name; float run, air, jump, weight; atk_t a[2]; } fchar_t;

// the five fighters on the character select screen
static const fchar_t FCHARS[5] = {

    // knight: sword, good reach
    { "Knight",  8.0f, 7.0f, 17.5f, 1.00f, { { 0.06f, 0.10f, 0.18f, 1.10f, 0.95f, 0.90f,  7, 5.0f, 12.0f, 40, 0, 0 },
                                            { 0.28f, 0.12f, 0.34f, 1.50f, 1.00f, 1.10f, 15, 7.0f, 18.0f, 38, 0, 0 } } },
    // brawler: fists, very fast jabs, launching uppercut
    { "Brawler", 8.5f, 7.0f, 17.5f, 1.05f, { { 0.03f, 0.06f, 0.10f, 0.80f, 1.00f, 0.60f,  4, 3.0f,  8.0f, 30, 0, 0 },
                                            { 0.18f, 0.12f, 0.30f, 0.75f, 1.40f, 0.85f, 13, 7.0f, 17.0f, 80, 0, 0 } } },
    // pyro: flame burst up close, fireball from afar
    { "Pyro",    7.5f, 6.5f, 17.5f, 0.95f, { { 0.05f, 0.10f, 0.20f, 1.00f, 0.90f, 0.80f,  5, 4.0f,  9.0f, 45, 0, 0 },
                                            { 0.25f, 0.90f, 0.30f, 0.90f, 1.00f, 0.50f,  9, 5.0f, 11.0f, 35, 1, 14.0f } } },
    // titan: slow and heavy, huge hammer
    { "Titan",   6.0f, 5.5f, 16.5f, 1.40f, { { 0.08f, 0.10f, 0.20f, 0.95f, 1.00f, 0.90f,  8, 6.0f, 11.0f, 35, 0, 0 },
                                            { 0.45f, 0.14f, 0.45f, 1.40f, 0.80f, 1.25f, 19, 8.0f, 21.0f, 42, 0, 0 } } },
    // volt: light and fast, lightning dash
    { "Volt",   10.0f, 8.0f, 18.5f, 0.80f, { { 0.04f, 0.08f, 0.14f, 0.90f, 0.70f, 0.70f,  5, 4.0f,  9.0f, 50, 0, 0 },
                                            { 0.15f, 0.25f, 0.25f, 0.30f, 0.90f, 0.90f, 11, 6.0f, 15.0f, 30, 2, 22.0f } } },
};


// ====================== GAME 2: BRAWL ARENA (stages) ===================================

// one platform: left and right edge, height (m), solid (1 = can't drop through), thickness below, sideways swing (m) and period (s)
typedef struct { float x0, x1, y; int solid; float thick, swing, period; } plat_t;

// stage 0, Training Grounds (simple): one stage and one platform
static const plat_t ST0[] = { { -12, 12, 0, 1, 3.0f, 0, 0 }, { -4.5f, 4.5f, 3.6f, 0, 0, 0, 0 } };

// stage 1, Sky Towers (medium): two side platforms and a top one
static const plat_t ST1[] = { { -11, 11, 0, 1, 3.0f, 0, 0 }, { -8, -2.5f, 3.6f, 0, 0, 0, 0 }, { 2.5f, 8, 3.6f, 0, 0, 0, 0 }, { -3, 3, 7.2f, 0, 0, 0, 0 } };

// stage 2, Clockwork Ruins (intricate): split stage over a pit, a moving bridge, three levels of platforms
static const plat_t ST2[] = { { -14, -4.5f, 0, 1, 3.0f, 0, 0 }, { 4.5f, 14, 0, 1, 3.0f, 0, 0 }, { -2.5f, 2.5f, 1.2f, 0, 0, 3.5f, 6.0f },
                              { -12, -6.5f, 3.8f, 0, 0, 0, 0 }, { 6.5f, 12, 3.8f, 0, 0, 0, 0 }, { -5.5f, -1.5f, 6.4f, 0, 0, 0, 0 },
                              { 1.5f, 5.5f, 6.4f, 0, 0, 0, 0 }, { -2, 2, 9.2f, 0, 0, 0, 0 } };

// one stage: name, platforms, how many, where the four fighters start (x)
typedef struct { const char *name; const plat_t *p; int n; float spawn[4]; float edge; } stage_t;

// the three stages
static const stage_t STAGES[3] = {
    { "Training Grounds", ST0, 2, { -6, 6, -9, 9 }, 12 },
    { "Sky Towers",       ST1, 4, { -6, 6, -9, 9 }, 11 },
    { "Clockwork Ruins",  ST2, 8, { -10, 10, -7, 7 }, 14 },
};


// ====================== GAME 2: BRAWL ARENA (fighter state and physics) ===================================

// fighters: the player is 0, computer fighters are 1-3
#define NFIGHT 4

// standing
#define FS_IDLE    0

// running
#define FS_RUN     1

// in the air
#define FS_AIR     2

// attacking
#define FS_ATTACK  3

// shielding
#define FS_SHIELD  4

// knocked back (can't act)
#define FS_HIT     5

// shield broken: dizzy
#define FS_DIZZY   6

// knocked out, waiting to come back
#define FS_DEAD    7

// out of lives
#define FS_OUT     8

// gravity (m/s²) and the fall speed limits (normal, fast fall)
#define GRAV       38.0f

// normal fall speed limit
#define MAX_FALL   18.0f

// fast fall speed (stick down in the air)
#define FAST_FALL  26.0f

// height of a fighter's body (m) and half its width
#define BODY_H     1.8f

// half the body width
#define BODY_R     0.45f

// one fighter
typedef struct {

    // character, position (feet) and velocity
    int ch; float x, y, vx, vy;

    // facing: +1 right, -1 left
    int face;

    // standing on platform (-1 = in the air), air jumps left, drop-through timer (s)
    int gnd, jumps; float drop_t;

    // state, attack being done (0 quick, 1 heavy), time into it (s), who it already hit (bits)
    int st, atk; float at; int hitmask;

    // damage (%), lives left, shield strength (0-100), time left of: knockback stun, invincibility, being knocked out
    float dmg; int stocks; float shield, stun, inv, dead_t;

    // last stick height (to spot "flicks" up and down)
    float prev_y;

    // who hit it last (gets the KO), and counters for the results
    int last_hit, kos, falls; float dealt;

    // the order it was knocked out of the match (0 = still in)
    int out_order;

    // computer fighters: thinking timer, skill (0..1), current plan
    float ai_t, ai_skill; int ai_dir, ai_target; float ai_shield;
} fighter_t;

// the four fighters
static fighter_t fighters[NFIGHT];

// true once every person is out of the match
static bool brawl_people_out(void) {
    // each person
    for (int i = 0; i < nhum; i++) if (fighters[i].st != FS_OUT) return false;
    // all out
    return true;
}

// stage chosen on the select screen (each person's fighter is in pick[])
static int brawl_stage = 0;

// fight clock (s): negative during the countdown
static float fight_t = 0.0f;

// how many fighters have been knocked out of the match so far
static int fight_outs = 0;

// projectiles (fireballs)
#define NPROJ 8

// one projectile: position, speed, owner, time left (s); owner -1 = empty
typedef struct { float x, y, vx; int owner; float life; } proj_t;

// the projectiles
static proj_t projs[NPROJ];

// colors and names of the fighters (sent to the page)
static const char *FIGHT_COL[NFIGHT] = { "#3d8bff", "#ff4d5e", "#3ddc84", "#ffc83d" };

// the stage being fought on
static const stage_t *stg = &STAGES[0];

// sideways offset of a moving platform right now
static float plat_dx(int i) {

    // the platform
    const plat_t *p = &stg->p[i];

    // still platforms don't move
    if (p->swing == 0.0f) return 0.0f;

    // a smooth back-and-forth swing
    return p->swing * sinf(2.0f * PI_F * fmaxf(fight_t, 0.0f) / p->period);
}

// sends the three stage layouts for the stage select screen
static void brawl_send_previews(void) {

    // each stage
    for (int s = 0; s < 3; s++) {

        // platforms as text "x0,x1,y,solid;..." (cm)
        char q[400]; int n = 0;

        // each platform
        for (int i = 0; i < STAGES[s].n; i++) n += snprintf(q + n, sizeof q - n, "%s%d,%d,%d,%d", i ? ";" : "", (int)(STAGES[s].p[i].x0 * 100), (int)(STAGES[s].p[i].x1 * 100), (int)(STAGES[s].p[i].y * 100), STAGES[s].p[i].solid);

        // send it
        q_event("bp", "\"s\":%d,\"pl\":\"%s\"", s, q);
    }
}

// sends the fight setup: stage, platforms (with their swing), fighters
static void brawl_send_setup(void) {

    // platforms as text "x0,x1,y,solid,swing,period;..." (cm, ms)
    char q[600]; int n = 0;

    // each platform
    for (int i = 0; i < stg->n; i++) n += snprintf(q + n, sizeof q - n, "%s%d,%d,%d,%d,%d,%d", i ? ";" : "", (int)(stg->p[i].x0 * 100), (int)(stg->p[i].x1 * 100), (int)(stg->p[i].y * 100), stg->p[i].solid, (int)(stg->p[i].swing * 100), (int)(stg->p[i].period * 1000));

    // stage, platforms, characters, colors, lives, time limit
    q_event("bs", "\"s\":%d,\"hum\":%d,\"pl\":\"%s\",\"ch\":\"%d,%d,%d,%d\",\"col\":\"%s,%s,%s,%s\",\"stk\":%d,\"tl\":%d", brawl_stage, nhum, q,
            fighters[0].ch, fighters[1].ch, fighters[2].ch, fighters[3].ch, FIGHT_COL[0], FIGHT_COL[1], FIGHT_COL[2], FIGHT_COL[3], BRAWL_STOCKS, BRAWL_TIME_S);
}

// puts a fighter back on the stage (start of the fight, or after a knock-out)
static void fighter_spawn(int i, float x, float y, bool respawn) {

    // the fighter
    fighter_t *F = &fighters[i];

    // position and no speed
    F->x = x; F->y = y; F->vx = 0; F->vy = 0;

    // face the middle of the stage
    F->face = x > 0 ? -1 : 1;

    // in the air until it lands
    F->gnd = -1; F->jumps = 1; F->drop_t = 0;

    // nothing going on
    F->st = FS_AIR; F->at = 0; F->stun = 0; F->dead_t = 0;

    // damage back to 0 %, full shield
    F->dmg = 0; F->shield = 100;

    // after a knock-out: 2 s of invincibility
    F->inv = respawn ? 2.0f : 0.0f;
}

// starts a fight: stage, characters, positions
static void brawl_fight_start(void) {

    // new random numbers
    rng_seed();

    // the stage
    stg = &STAGES[brawl_stage];

    // characters for the computer fighters: all different from the people's and from each other
    int used = 0;

    // mark the people's fighters as used
    for (int i = 0; i < nhum; i++) used |= 1 << pick[i];

    // each fighter
    for (int i = 0; i < NFIGHT; i++) {

        // the fighter
        fighter_t *F = &fighters[i];

        // clear it
        memset(F, 0, sizeof *F);

        // a person's choice, or a random unused character
        if (i < nhum) F->ch = pick[i];

        // computer: pick one not used yet
        else { int c; do c = rnd(5); while (used & (1 << c)); used |= 1 << c; F->ch = c; }

        // lives
        F->stocks = BRAWL_STOCKS;

        // start position, dropping onto the stage
        fighter_spawn(i, stg->spawn[i], 1.5f, false);

        // nobody hit it yet
        F->last_hit = -1;

        // computer skill: 0.55, 0.7, 0.85
        F->ai_skill = 0.4f + 0.15f * i;
    }

    // no projectiles
    for (int p = 0; p < NPROJ; p++) projs[p].owner = -1;

    // countdown: 3 s before GO
    fight_t = -3.0f;

    // nobody out yet
    fight_outs = 0;

    // fighting
    g_sub = BS_FIGHT;

    // tell the page
    brawl_send_setup();

    // tell the serial monitor
    printf("# BRAWL: %d people on %s\n", nhum, stg->name);
}

// is the fighter standing over some platform (so walking is safe)? used by the computer fighters
static bool over_platform(float x, float y) {

    // each platform below the fighter
    for (int i = 0; i < stg->n; i++) if (stg->p[i].y <= y + 0.1f && x > stg->p[i].x0 + plat_dx(i) && x < stg->p[i].x1 + plat_dx(i)) return true;

    // nothing below
    return false;
}

// the computer fighter's "controller" for one step
static void brawl_ai(int i, pad_t *p) {

    // the fighter
    fighter_t *F = &fighters[i];

    // start from nothing pressed (the stick keeps its last direction)
    memset(p, 0, sizeof *p);

    // keep walking the planned way
    p->x = (float)F->ai_dir;

    // keep shielding while the plan says so
    if (F->ai_shield > 0.0f) { F->ai_shield -= DT; p->held |= BT_17; p->x = 0; }

    // think every 0.12-0.3 s (better fighters think faster)
    F->ai_t -= DT;

    // not time yet
    if (F->ai_t > 0.0f) return;

    // next think
    F->ai_t = 0.3f - 0.18f * F->ai_skill + rndf() * 0.08f;

    // knocked off the stage: head back to the middle, jump when falling below the stage
    if (!over_platform(F->x, F->y) || F->y < -0.5f) {

        // toward the middle
        F->ai_dir = F->x > 0 ? -1 : 1; p->x = (float)F->ai_dir;

        // falling and low: jump (a "flick" up)
        if (F->vy < 0.0f && F->y < 1.5f) p->y = 1.0f;

        // done thinking
        return;
    }

    // pick the nearest opponent still in the fight
    int t = -1; float best = 1e9f;

    // each other fighter
    for (int j = 0; j < NFIGHT; j++) {
        // not itself, not out, not knocked out right now
        if (j == i || fighters[j].st >= FS_DEAD) continue;

        // distance (the player looks a little closer: computers like to pick on them)
        float d = fabsf(fighters[j].x - F->x) + fabsf(fighters[j].y - F->y) * 1.5f - (j == 0 ? 2.0f : 0.0f);

        // nearest so far
        if (d < best) { best = d; t = j; }
    }

    // nobody left
    if (t < 0) { F->ai_dir = 0; return; }

    // the target
    fighter_t *T = &fighters[t];

    // where it is
    float dx = T->x - F->x, dy = T->y - F->y;

    // the quick and heavy attacks
    const atk_t *q = &FCHARS[F->ch].a[0], *h = &FCHARS[F->ch].a[1];

    // the target is attacking close by: maybe shield
    if (T->st == FS_ATTACK && fabsf(dx) < 2.6f && fabsf(dy) < 1.5f && rndf() < 0.45f * F->ai_skill && F->shield > 40.0f) { F->ai_shield = 0.35f; F->ai_dir = 0; return; }

    // face the target before attacking
    int want_face = dx >= 0 ? 1 : -1;

    // in range of the quick attack: attack (sometimes the heavy one)
    if (fabsf(dx) < q->ox + q->r + 0.5f && fabsf(dy) < 1.4f && rndf() < 0.55f + 0.4f * F->ai_skill) {
        // turn first if needed (by walking a tiny bit toward it)
        if (want_face != F->face) { F->ai_dir = want_face; return; }

        // heavy sometimes (if it reaches), quick otherwise
        p->press |= (h->kind == 0 && fabsf(dx) < h->ox + h->r && rndf() < 0.35f) ? BT_16 : BT_18;

        // stand still while attacking
        F->ai_dir = 0;

        // done
        return;
    }

    // pyro: fireball from mid range on the same level
    if (h->kind == 1 && fabsf(dy) < 1.0f && fabsf(dx) > 4.0f && fabsf(dx) < 11.0f && rndf() < 0.35f) { if (want_face != F->face) { F->ai_dir = want_face; return; } p->press |= BT_16; F->ai_dir = 0; return; }

    // volt: lightning dash from a few meters
    if (h->kind == 2 && fabsf(dy) < 0.8f && fabsf(dx) > 2.0f && fabsf(dx) < 5.5f && rndf() < 0.3f) { if (want_face != F->face) { F->ai_dir = want_face; return; } p->press |= BT_16; F->ai_dir = 0; return; }

    // walk toward the target (stop when close)
    F->ai_dir = fabsf(dx) > 0.8f ? want_face : 0;

    // don't walk off the edge of the stage
    if (!over_platform(F->x + F->ai_dir * 1.5f, F->y) && F->gnd >= 0 && stg->p[F->gnd].solid) F->ai_dir = 0;

    // the target is higher: jump up a level
    if (dy > 2.0f && F->gnd >= 0) p->y = 1.0f;

    // the target is lower and we're on a soft platform: drop down
    else if (dy < -2.0f && F->gnd >= 0 && !stg->p[F->gnd].solid) p->y = -1.0f;

    // walk
    p->x = (float)F->ai_dir;
}


// hits fighter v with attack a from attacker k (dir = which way it is sent); handles shields
static void brawl_hit(int k, int v, const atk_t *a, int dir, float hx, float hy) {
    
    // the victim
    fighter_t *V = &fighters[v];

    // invincible, knocked out, or out of the match
    if (V->inv > 0.0f || V->st >= FS_DEAD) return;

    // shielding: the shield takes it
    if (V->st == FS_SHIELD && V->shield > 0.0f) {

        // the shield weakens
        V->shield -= a->dmg * 1.3f;

        // pushed back a little
        V->vx = dir * 3.0f;

        // shield broken: dizzy for 1.8 s
        if (V->shield <= 0.0f) { V->st = FS_DIZZY; V->stun = 1.8f; V->shield = 0.0f; q_event("be", "\"e\":4,\"v\":%d", v); }

        // otherwise just a block
        else q_event("be", "\"e\":2,\"a\":%d,\"v\":%d,\"x\":%d,\"y\":%d", k, v, (int)(hx * 100), (int)(hy * 100));

        // done
        return;
    }

    // damage
    V->dmg += a->dmg;

    // the attacker's total
    fighters[k].dealt += a->dmg;

    // remembered for the knock-out credit
    V->last_hit = k;

    // knockback speed: grows with damage, smaller for heavy fighters
    float kb = (a->kb + a->growth * V->dmg / 100.0f) / FCHARS[V->ch].weight;

    // launch direction
    float ang = a->angle * PI_F / 180.0f;

    // launch
    V->vx = dir * cosf(ang) * kb; V->vy = sinf(ang) * kb;

    // in the air now
    V->gnd = -1;

    // stunned for longer the harder the hit
    V->st = FS_HIT; V->stun = 0.15f + kb * 0.022f;

    // tell the page: who hit whom, how hard, where
    q_event("be", "\"e\":1,\"a\":%d,\"v\":%d,\"d\":%d,\"x\":%d,\"y\":%d,\"h\":%d", k, v, (int)a->dmg, (int)(hx * 100), (int)(hy * 100), a->dmg >= 9 ? 1 : 0);
}


// shortest distance from point (px, py) to fighter v's body (a vertical capsule)
static float body_dist(int v, float px, float py) {

    // the fighter
    fighter_t *V = &fighters[v];

    // the body runs from 0.45 m above the feet to 0.45 m below the head
    float y = clampf(py, V->y + BODY_R, V->y + BODY_H - BODY_R);

    // distance to that closest point
    return sqrtf((px - V->x) * (px - V->x) + (py - y) * (py - y));
}

// one physics step for fighter i with controller p
static void fighter_step(int i, const pad_t *p) {

    // the fighter and its character
    fighter_t *F = &fighters[i]; const fchar_t *C = &FCHARS[F->ch];

    // out of the match: nothing to do
    if (F->st == FS_OUT) return;

    // knocked out: wait, then come back from above (or leave the match)
    if (F->st == FS_DEAD) {
        // count down
        F->dead_t -= DT;

        // time to come back
        if (F->dead_t <= 0.0f) fighter_spawn(i, 0.0f, 10.0f, true);

        // done
        return;
    }

    // timers
    F->inv = fmaxf(0.0f, F->inv - DT); F->drop_t = fmaxf(0.0f, F->drop_t - DT);

    // stick flicks: up = jump, down = drop through (only on the moment it crosses)
    bool up = p->y > 0.55f && F->prev_y <= 0.35f, down = p->y < -0.55f && F->prev_y >= -0.35f;

    // remember for next step
    F->prev_y = p->y;

    // before GO nobody moves
    bool frozen = fight_t < 0.0f;

    // can it act? (not stunned, dizzy or mid-attack)
    bool can_act = !frozen && F->st != FS_HIT && F->st != FS_DIZZY && F->st != FS_ATTACK;

    // stun and dizziness wear off
    if (F->st == FS_HIT || F->st == FS_DIZZY) { F->stun -= DT; if (F->stun <= 0.0f) F->st = F->gnd >= 0 ? FS_IDLE : FS_AIR; }

    // shield: hold GP17 on the ground (it drains while held and refills when not)
    if (can_act && (p->held & BT_17) && F->gnd >= 0 && F->shield > 5.0f) F->st = FS_SHIELD;

    // let go of the shield
    else if (F->st == FS_SHIELD) F->st = FS_IDLE;

    // shield strength
    F->shield = (F->st == FS_SHIELD) ? F->shield - 22.0f * DT : fminf(100.0f, F->shield + 15.0f * DT);

    // shield worn out while holding it: dizzy
    if (F->st == FS_SHIELD && F->shield <= 0.0f) { F->st = FS_DIZZY; F->stun = 1.8f; F->shield = 0.0f; q_event("be", "\"e\":4,\"v\":%d", i); }

    // the shield stops everything else
    if (F->st == FS_SHIELD) can_act = false;

    // attacks: GP18 quick, GP16 heavy
    if (can_act && (p->press & (BT_18 | BT_16))) { F->st = FS_ATTACK; F->atk = (p->press & BT_18) ? 0 : 1; F->at = 0.0f; F->hitmask = 0; }

    // jumping: from the ground, or once more in the air
    if (can_act && up) {
        // from the ground: a full jump
        if (F->gnd >= 0) { F->vy = C->jump; F->gnd = -1; F->st = FS_AIR; }

        // in the air: a slightly smaller second jump
        else if (F->jumps > 0) { F->vy = C->jump * 0.88f; F->jumps--; }
    }

    // dropping through a soft platform
    if (can_act && down && F->gnd >= 0 && !stg->p[F->gnd].solid) { F->drop_t = 0.3f; F->gnd = -1; F->y -= 0.05f; F->st = FS_AIR; }

    // facing follows the stick (not mid-attack or stunned)
    if (can_act && fabsf(p->x) > 0.2f) F->face = p->x > 0 ? 1 : -1;

    // the attack in progress
    if (F->st == FS_ATTACK) {
        // the attack's data
        const atk_t *a = &C->a[F->atk];

        // time into it
        float t0 = F->at; F->at += DT;

        // the projectile leaves when the wind-up ends
        if (a->kind == 1 && t0 < a->startup && F->at >= a->startup) {
            // a free slot
            for (int s = 0; s < NPROJ; s++) if (projs[s].owner < 0) { projs[s] = (proj_t){ F->x + F->face * a->ox, F->y + a->oy, F->face * a->speed, i, a->active }; q_event("be", "\"e\":7,\"a\":%d", i); break; }
        }

        // dash: rush forward while active
        if (a->kind == 2 && F->at >= a->startup && F->at < a->startup + a->active) F->vx = F->face * a->speed;

        // close-range and dash hitboxes while active
        if (a->kind != 1 && F->at >= a->startup && F->at < a->startup + a->active) {
            // hitbox center
            float hx = F->x + F->face * a->ox, hy = F->y + a->oy;

            // each other fighter not hit yet by this attack
            for (int v = 0; v < NFIGHT; v++) if (v != i && !(F->hitmask & (1 << v)) && body_dist(v, hx, hy) < a->r + BODY_R) { F->hitmask |= 1 << v; brawl_hit(i, v, a, F->face, hx, hy); }
        }

        // finished: back to normal
        if (F->at >= a->startup + a->active + a->recovery) F->st = F->gnd >= 0 ? FS_IDLE : FS_AIR;
    }

    // horizontal movement
    float tx = (can_act || F->st == FS_ATTACK) ? p->x : 0.0f;

    // on the ground: run (no running while attacking, a dash sets its own speed)
    if (F->gnd >= 0) {
        // the speed the fighter is trying to reach
        float want = (F->st == FS_ATTACK || F->st == FS_SHIELD || frozen || F->st == FS_DIZZY) ? 0.0f : tx * C->run;

        // dashing: keep the dash speed
        if (!(F->st == FS_ATTACK && C->a[F->atk].kind == 2 && F->at >= C->a[F->atk].startup && F->at < C->a[F->atk].startup + C->a[F->atk].active)) F->vx = approach(F->vx, want, (F->st == FS_HIT ? 20.0f : 60.0f) * DT);

        // standing or running
        if (F->st == FS_IDLE || F->st == FS_RUN || F->st == FS_AIR) F->st = fabsf(F->vx) > 0.5f ? FS_RUN : FS_IDLE;
    }

    // in the air: steer gently, fall
    else {
        // air control (not while knocked back)
        if (F->st != FS_HIT && !(F->st == FS_ATTACK && C->a[F->atk].kind == 2)) F->vx = approach(F->vx, tx * C->air, 30.0f * DT);

        // knocked back: air slows it a little
        else F->vx *= expf(-0.6f * DT);

        // gravity
        F->vy -= GRAV * DT;

        // fall speed limit (faster with the stick held down)
        F->vy = fmaxf(F->vy, (p->y < -0.55f && F->vy < 0.0f && F->st != FS_HIT) ? -FAST_FALL : (F->st == FS_HIT ? -30.0f : -MAX_FALL));

        // falling and not doing anything else
        if (F->st == FS_IDLE || F->st == FS_RUN) F->st = FS_AIR;
    }

    // frozen before GO
    if (frozen) F->vx = 0;

    // where it was (to see if it crossed a platform)
    float oy = F->y;

    // riding a moving platform: move with it
    if (F->gnd >= 0) F->x += plat_dx(F->gnd) - (stg->p[F->gnd].swing == 0.0f ? 0.0f : stg->p[F->gnd].swing * sinf(2.0f * PI_F * fmaxf(fight_t - DT, 0.0f) / stg->p[F->gnd].period));

    // move
    F->x += F->vx * DT; F->y += F->vy * DT;

    // standing: walked off the edge?
    if (F->gnd >= 0) {

        // the platform
        const plat_t *pl = &stg->p[F->gnd];

        // past its edges: falling
        if (F->x < pl->x0 + plat_dx(F->gnd) - 0.2f || F->x > pl->x1 + plat_dx(F->gnd) + 0.2f) { F->gnd = -1; if (F->st == FS_IDLE || F->st == FS_RUN) F->st = FS_AIR; }

        // stays on top
        else F->y = pl->y;
    }

    // in the air: land on a platform when falling through its top
    else if (F->vy <= 0.0f) {

        // each platform
        for (int k = 0; k < stg->n; k++) {

            // the platform
            const plat_t *pl = &stg->p[k];

            // dropping through soft platforms
            if (!pl->solid && F->drop_t > 0.0f) continue;

            // edges right now
            float x0 = pl->x0 + plat_dx(k), x1 = pl->x1 + plat_dx(k);

            // crossed the top this step, over the platform
            if (oy >= pl->y - 0.02f && F->y <= pl->y && F->x > x0 - 0.2f && F->x < x1 + 0.2f) {
                // land
                F->y = pl->y; F->vy = 0; F->gnd = k; F->jumps = 1;

                // knocked back: a hard landing ends it sooner
                if (F->st == FS_HIT) F->stun *= 0.5f;

                // back to standing
                if (F->st == FS_AIR) F->st = FS_IDLE;

                // landed
                break;
            }
        }
    }


    // solid stage blocks: can't walk into their sides from below
    for (int k = 0; k < stg->n; k++) {
        // the platform
        const plat_t *pl = &stg->p[k];

        // only solid ones, and only if the fighter is inside the block
        if (!pl->solid || F->gnd == k || F->y >= pl->y || F->y < pl->y - pl->thick || F->x < pl->x0 || F->x > pl->x1) continue;

        // pushed out of the nearest side
        if (F->x - pl->x0 < pl->x1 - F->x) F->x = pl->x0 - 0.01f; else F->x = pl->x1 + 0.01f;

        // stopped
        F->vx = 0;
    }

    // out of the blast zone: knocked out
    if (fabsf(F->x) > stg->edge + 12.0f || F->y < -9.0f || F->y > 22.0f) {
        // one life lost
        F->stocks--; F->falls++;

        // credit the knock-out to whoever hit it last
        if (F->last_hit >= 0) fighters[F->last_hit].kos++;

        // out of the match?
        if (F->stocks <= 0) { F->st = FS_OUT; F->out_order = ++fight_outs; }

        // otherwise back in 1.3 s
        else { F->st = FS_DEAD; F->dead_t = 1.3f; }

        // tell the page
        q_event("be", "\"e\":3,\"v\":%d,\"a\":%d,\"x\":%d,\"y\":%d,\"o\":%d", i, F->last_hit, (int)(clampf(F->x, -stg->edge - 12, stg->edge + 12) * 100), (int)(clampf(F->y, -9, 22) * 100), F->stocks <= 0 ? 1 : 0);

        // nobody hit it yet in its new life
        F->last_hit = -1;
    }
}

// moves the fireballs and checks what they hit
static void brawl_proj_step(void) {

    // each projectile
    for (int s = 0; s < NPROJ; s++) {

        // the projectile
        proj_t *P = &projs[s];

        // empty slot
        if (P->owner < 0) continue;

        // move
        P->x += P->vx * DT;

        // burnt out
        if ((P->life -= DT) <= 0.0f) { P->owner = -1; continue; }

        // each fighter it could hit
        for (int v = 0; v < NFIGHT; v++) {

            // not its owner, and touching
            if (v == P->owner || body_dist(v, P->x, P->y) > FCHARS[fighters[P->owner].ch].a[1].r + BODY_R) continue;

            // invincible or gone: flies through
            if (fighters[v].inv > 0.0f || fighters[v].st >= FS_DEAD) continue;

            // hit (or blocked)
            brawl_hit(P->owner, v, &FCHARS[fighters[P->owner].ch].a[1], P->vx > 0 ? 1 : -1, P->x, P->y);

            // the fireball is used up
            P->owner = -1;

            // done
            break;
        }
    }
}

// the match is over: places and the results message
static void brawl_send_results(void) {

    // places: still in = better; among those still in, more lives then less damage is better
    char q[300]; int n = 0;

    // each fighter works out its place by counting who did better
    for (int i = 0; i < NFIGHT; i++) {
        // starts at 1st
        int place = 1;

        // compare with every other
        for (int j = 0; j < NFIGHT; j++) {
            // not itself
            if (i == j) continue;

            // the two
            fighter_t *A = &fighters[i], *B = &fighters[j];

            // b is better if: a is out and b isn't, or both out and b lasted longer, or both in and b has more lives / less damage
            bool better = (A->out_order && !B->out_order) || (A->out_order && B->out_order && B->out_order > A->out_order) ||
                          (!A->out_order && !B->out_order && (B->stocks > A->stocks || (B->stocks == A->stocks && (B->dmg < A->dmg || (B->dmg == A->dmg && j < i)))));

            // one more ahead
            if (better) place++;
        }

        // fighter, character, place, knock-outs, falls, damage dealt
        n += snprintf(q + n, sizeof q - n, "%s%d,%d,%d,%d,%d,%d", i ? ";" : "", i, fighters[i].ch, place, fighters[i].kos, fighters[i].falls, (int)fighters[i].dealt);
    }

    // send it
    q_event("bx", "\"s\":%d,\"r\":\"%s\"", brawl_stage, q);

    // results screen
    g_sub = BS_RESULTS;

    // tell the serial monitor
    printf("# BRAWL results: %s\n", q);
}

// one game step of a fight
static void brawl_fight_step(void) {
    // the fight clock
    fight_t += DT;

    // "GO" when the countdown ends
    if (fight_t >= 0.0f && fight_t - DT < 0.0f) q_event("be", "\"e\":6");

    // each fighter: a person's pad or a computer's
    for (int i = 0; i < NFIGHT; i++) {
        // a computer's pad
        pad_t ai;

        // a person
        if (i < nhum) fighter_step(i, &ppad[i]);

        // computer
        else { brawl_ai(i, &ai); fighter_step(i, &ai); }
    }

    // fireballs
    brawl_proj_step();

    // fighters still in the match
    int in = 0;

    // count them
    for (int i = 0; i < NFIGHT; i++) if (fighters[i].st != FS_OUT) in++;

    // one (or none) left, every person is out, or time is up: results
    if (in <= 1 || brawl_people_out() || fight_t > BRAWL_TIME_S) brawl_send_results();
}

// sends one fight frame
static void brawl_send_frame(void) {

    // fighters as text
    char fs[400]; int n = 0;

    // each: x, y (cm), facing, state, attack, time into it (ms), damage, lives, shield, invincible, x speed (cm/s)
    for (int i = 0; i < NFIGHT; i++) {

        // the fighter
        fighter_t *F = &fighters[i];

        // add it
        n += snprintf(fs + n, sizeof fs - n, "%s%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d", i ? ";" : "", (int)(F->x * 100), (int)(F->y * 100), F->face, F->st, F->atk, (int)(F->at * 1000), (int)F->dmg, F->stocks, (int)F->shield, F->inv > 0.0f, (int)(F->vx * 100));
    }

    // fireballs as text
    char ps[200]; int m = 0; ps[0] = 0;

    // each fireball
    for (int s = 0; s < NPROJ; s++) if (projs[s].owner >= 0) m += snprintf(ps + m, sizeof ps - m, "%s%d,%d,%d,%d", m ? ";" : "", (int)(projs[s].x * 100), (int)(projs[s].y * 100), projs[s].vx > 0 ? 1 : -1, projs[s].owner);

    // send it
    send_frame("bf", "\"t\":%llu,\"ft\":%d,\"f\":\"%s\",\"p\":\"%s\"", (unsigned long long)time_us_64(), (int)(fight_t * 1000), fs, ps);
}

// a game step while Brawl Arena is the active game
static void brawl_update(void) {

    // choose fighters: every person moves their own cursor and presses OK when ready
    if (g_sub == BS_CHAR) {

        // 1 = everyone is ready, -1 = player 1 pressed BACK while not ready
        int r = picks_update(5);

        // everyone ready: choose the stage
        if (r > 0) { g_sub = BS_STAGE; g_cursor = brawl_stage; brawl_send_previews(); }

        // back to the lobby
        else if (r < 0) { g_mode = MODE_LOBBY; g_sub = 0; }
    }

    // choose a stage (anyone's stick)
    else if (g_sub == BS_STAGE) {

        // left/right moves the cursor
        int d = menu_dir_x();

        // moved
        if (d) g_cursor = (g_cursor + d + 3) % 3;

        // OK: fight!
        if (menu_ok()) { brawl_stage = g_cursor; brawl_fight_start(); }

        // BACK: fighters
        else if (menu_back()) picks_start(BS_CHAR);
    }

    // fighting
    else if (g_sub == BS_FIGHT) brawl_fight_step();

    // results: OK = fight again, BACK = fighters
    else if (g_sub == BS_RESULTS) {
        // fight again
        if (menu_ok()) brawl_fight_start();

        // back to the fighters
        else if (menu_back()) picks_start(BS_CHAR);
    }
}



// ====================== CONTROLLER LINK (UDP port 4760) ===================================

// packets from controllers (text, one per datagram):
//   "H <kind> <id hex> <web>"    hello, twice a second: kind 1 bowling, 2 guitar, 3 stick; web 1 = it serves a game page
//   "P <id hex> <x> <y> <held>"  stick (-100..100) and buttons held (BT_ bits), 100 times a second

// packets to controllers:
//   "W <slot> <player> <game> <act> <paused>"   welcome / status, twice a second and on every change: game 0 = be a pad,
//   1 = run bowling, 2 = run Guitar Zero, 3 = run Color Recall; act goes up for "back to song selection";
//   paused = 1 while the pause menu or its 3-2-1 countdown is up (the controller's game freezes)

// the UDP "socket" for controllers
static struct udp_pcb *ctl_pcb;

// what the console wants each controller to do (0 = be a pad, 1 = run bowling, 2 = run Guitar Zero, 3 = run Color Recall)
static int ctl_game_for(int i) {

    // only while a controller game is on the TV, and only for the controller that passed the check
    if (g_mode != MODE_EXT || i != g_check_ctl) return 0;

    // bowling, guitar zero or color recall
    return g_pick == G_BOWL ? 1 : g_pick == G_RUSH ? 2 : 3;
}

// the controller running a controller game should freeze: pause menu or 3-2-1 countdown up
static int ctl_paused_for(int i) {

    // only the controller running the game on the TV
    if (g_mode != MODE_EXT || i != g_check_ctl) return 0;

    // paused, or counting down after RESUME
    return (g_paused || time_us_64() < g_count_until) ? 1 : 0;
}


// sends the status packet to one controller
static void ctl_tell(int i) {

    // the controller
    ctl_t *C = &ctls[i];

    // only connected ones
    if (!C->on) return;

    // the text
    char t[48]; int n = snprintf(t, sizeof t, "W %d %d %d %d %d", i, C->player, ctl_game_for(i), g_ext_act, ctl_paused_for(i));

    // a packet buffer from lwIP
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);

    // out of memory: try again next time
    if (!p) return;

    // copy the text in
    memcpy(p->payload, t, n);

    // send it to the controller's reply port
    udp_sendto(ctl_pcb, p, &C->ip, CTL_REPLY_PORT);

    // done with the buffer
    pbuf_free(p);
}

// tells every controller what to do (called twice a second and whenever something changes)
static void ctl_tell_all(void) {

    // take the lwIP lock
    cyw43_arch_lwip_begin();

    // each controller
    for (int i = 0; i < NCTL; i++) ctl_tell(i);

    // release it
    cyw43_arch_lwip_end();
}

// called by lwIP when a controller packet arrives
static void ctl_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {
    
    // copy the text out (packets are short)
    char t[64]; int n = pbuf_copy_partial(p, t, sizeof t - 1, 0); t[n] = 0;

    // done with the buffer
    pbuf_free(p);

    // the time now
    uint64_t now = time_us_64();

    // hello: register (or refresh) the controller
    if (t[0] == 'H') {

        // kind, ID, web page flag
        int kind = 0, web = 0; unsigned long id = 0;

        // read them
        if (sscanf(t + 1, "%d %lx %d", &kind, &id, &web) < 2 || kind < CT_BOWL || kind > CT_STICK) return;

        // its slot
        int i = ctl_slot((uint32_t)id);

        // all 3 slots taken by other controllers
        if (i < 0) return;

        // the controller
        ctl_t *C = &ctls[i];

        // newly connected: start clean
        if (!C->on || C->id != (uint32_t)id) { memset(C, 0, sizeof *C); printf("# controller %d connected: kind %d at %s\n", i, kind, ipaddr_ntoa(addr)); }

        // fill it in
        C->on = true; C->type = kind; C->id = (uint32_t)id; C->web = web != 0; C->ip = *addr; C->last_us = now;

        // answer at once so its LED shows "connected"
        ctl_tell(i);
    }

    // pad: stick and buttons
    else if (t[0] == 'P') {

        // ID, stick, buttons
        unsigned long id = 0; int x = 0, y = 0, held = 0;

        // read them
        if (sscanf(t + 1, "%lx %d %d %d", &id, &x, &y, &held) < 4) return;

        // find its slot (it must have said hello first)
        for (int i = 0; i < NCTL; i++) {

            // the controller
            ctl_t *C = &ctls[i];

            // not this one
            if (!C->on || C->id != (uint32_t)id) continue;

            // silent for too long: the link stalled, so the next packets are an old backlog arriving all at once
            if (C->last_pad_us && now - C->last_pad_us > STALL_US) { C->stale_until = now + CATCHUP_US; printf("# controller %d: link stalled %lu ms, skipping its backlog\n", i, (unsigned long)((now - C->last_pad_us) / 1000)); }

            // remember when this one came
            C->last_pad_us = now;

            // catching up: the presses and stick moves in the backlog are old news
            bool stale = now < C->stale_until;

            // buttons that went down / up since its last packet (not from the backlog)
            if (!stale) { C->press_acc |= (uint8_t)(held & ~C->held); C->rel_acc |= (uint8_t)(~held & C->held); }

            // the buttons held now (no press counted, so a button still down after the stall needs a new press)
            C->held = (uint8_t)held;

            // the stick: centerd while catching up, live otherwise
            C->x = stale ? 0.0f : clampf(x / 100.0f, -1.0f, 1.0f); C->y = stale ? 0.0f : clampf(y / 100.0f, -1.0f, 1.0f);

            // still alive
            C->last_us = now; C->pkts++; C->ip = *addr;

            // found
            break;
        }
    }
}

// starts listening for controllers
static void ctl_start(void) {

    // a new UDP pcb
    ctl_pcb = udp_new();

    // listen on port 4760 on every address
    udp_bind(ctl_pcb, IP_ANY_TYPE, CTL_PORT);

    // our receive function
    udp_recv(ctl_pcb, ctl_recv, NULL);
}


// ====================== CONSOLE SCREENS (home, controller check, lobby, controller games) ===================================


// the controller kind each game needs: bowling, guitar(zero), guitar(color), stick, stick (multiplay)
static const int GAME_NEEDS[NGAMES] = { CT_BOWL, CT_GUITAR, CT_GUITAR, CT_STICK, CT_STICK };


// (written further down) the dropped controller is back
static bool pause_dropped_back(void);


// seconds left in the 3-2-1 countdown after RESUME (0 = none)
static int count_left(void) {

    // the time now
    uint64_t now = time_us_64();

    // none running
    if (now >= g_count_until) return 0;

    // whole seconds, rounded up
    return (int)((g_count_until - now + 999999u) / 1000000u);
}


// tells the page which screen to show and everything on it
static void send_state(void) {

    // the IP of the controller running a game (for the TV to show its page)
    const char *ip = (g_check_ctl >= 0 && ctls[g_check_ctl].type != CT_NONE) ? ipaddr_ntoa(&ctls[g_check_ctl].ip) : "";

    // the whole state in one small message
    q_event("st", "\"m\":%d,\"s\":%d,\"c\":%d,\"g\":%d,\"need\":%d,\"ck\":%d,\"ip\":\"%s\",\"nh\":%d,\"pc\":\"%d,%d,%d\",\"pk\":\"%d,%d,%d\",\"rd\":\"%d,%d,%d\",\"kc\":%d,\"bs\":%d,\"pz\":%d,\"ps\":%d,\"pn\":%d,\"pw\":%d,\"wt\":%d,\"hr\":%d,\"ht\":%d,\"hp\":%d,\"cd\":%d,\"pb\":%d",
            g_mode, g_sub, g_cursor, g_pick, GAME_NEEDS[g_pick], g_check_ctl, ip, nhum, plr_ctl[0], plr_ctl[1], plr_ctl[2],
            pick[0], pick[1], pick[2], ready[0], ready[1], ready[2], kart_course, brawl_stage, g_paused, g_pause_sel, g_pause_n, g_pause_why, wait_kind(),
            g_home_row, g_top_sel, g_help, count_left(), pause_dropped_back());
}

// writes each controller's player number from the player list
static void players_sync(void) {

    // nobody plays yet
    for (int i = 0; i < NCTL; i++) ctls[i].player = 0;

    // each person
    for (int p = 0; p < nhum; p++) if (plr_ctl[p] >= 0) ctls[plr_ctl[p]].player = p + 1;
}

// back to the home screen: no players, every controller becomes a pad again
static void go_home(void) {

    // home (and never paused there, nothing to wait for)
    g_mode = MODE_HOME; g_sub = 0; g_cursor = g_pick; g_paused = false; g_ext_off_since = 0;

    // the stick starts on the game tiles, the controller guide closed
    g_home_row = 0; g_help = 0; ui_help_req = -1;

    // no controller game
    g_check_ctl = -1;

    // no players
    nhum = 1; for (int p = 0; p < 4; p++) plr_ctl[p] = -1;

    // controllers learn it now
    players_sync(); ctl_tell_all();

    // tell the serial monitor
    printf("# HOME\n");
}

// starts pico kart or brawl arena with the players from the lobby (the hub's "GAME n" door)
static void select_game(int g) {

    // switch
    g_mode = g;

    // everyone chooses their vehicle / fighter first
    picks_start(0);

    // tell the serial monitor
    printf("# GAME -> %s with %d people\n", g == MODE_KART ? "Pico Kart" : "Brawl Arena", nhum);
}


// home: left/right picks a game tile, OK goes to the controller check; up reaches the top bar buttons
static void home_update(void) {

    // the mouse opened, turned or closed the controller guide on the page
    if (ui_help_req >= 0) { g_help = ui_help_req; ui_help_req = -1; }

    // left/right
    int d = menu_dir_x();

    // up (+1) / down (-1)
    int dy = menu_dir_y();

    // the controller guide is open: left/right turns its pages, OK or BACK closes it
    if (g_help) {

        // turn the page (wraps over the 6 pages)
        if (d) g_help = (g_help - 1 + d + 6) % 6 + 1;

        // close it
        if (menu_ok() || menu_back()) g_help = 0;

        // nothing else moves while it is open
        return;
    }

    // on the top bar buttons
    if (g_home_row == 1) {

        // down: back to the game tiles
        if (dy < 0) { g_home_row = 0; return; }

        // left/right: the other button
        if (d) g_top_sel = 1 - g_top_sel;

        // OK on the controller guide: open its first page
        if (menu_ok() && g_top_sel == 0) g_help = 1;

        // OK on full screen: the page switches full screen on or off
        else if (menu_ok()) q_event("fs", "\"n\":1");

        // done
        return;
    }

    // up: the top bar buttons (starting on the controller guide)
    if (dy > 0) { g_home_row = 1; g_top_sel = 0; return; }

    // move (wraps over the 5 tiles)
    if (d) g_cursor = (g_cursor + d + NGAMES) % NGAMES;

    // OK: check the controller
    if (menu_ok()) { g_pick = g_cursor; g_mode = MODE_CHECK; g_check_ctl = -1; }
}

// controller check: waits for OK (the BT_18 button) on a controller of the right kind
static void check_update(void) {

    // the kind needed
    int need = GAME_NEEDS[g_pick];

    // each controller
    for (int i = 0; i < NCTL; i++) {

        // its OK button pressed? (GP18 on the stick and guitar, the green grip on the bowling controller)
        if (!(cpad[i].press & BT_18)) continue;

        // the wrong kind: tell the TV (it shows "that is the X controller")
        if (ctls[i].type != need) { q_event("cw", "\"i\":%d,\"t\":%d", i, ctls[i].type); continue; }

        // the right one
        g_check_ctl = i;

        // bowling, guitar zero or color recall: that controller runs its own game, the TV shows its page
        if (g_pick <= G_RECALL) { g_mode = MODE_EXT; ctls[i].player = 1; ctl_tell_all(); printf("# controller %d runs game %d\n", i, ctl_game_for(i)); }

        // kart or brawl: this controller is player 1, then the lobby
        else { nhum = 1; plr_ctl[0] = i; plr_ctl[1] = plr_ctl[2] = plr_ctl[3] = -1; players_sync(); g_mode = MODE_LOBBY; g_sub = 0; ctl_tell_all(); }

        // done
        return;
    }

    // BACK on any controller: home
    if (menu_back()) go_home();
}

// lobby: other controllers press OK to join (up to 3 people), BACK to leave; player 1 presses OK to start
static void lobby_update(void) {

    // drop people whose controller switched off (player 1 leaving ends the lobby)
    for (int p = nhum - 1; p >= 0; p--) {

        // still there
        if (plr_ctl[p] >= 0 && ctls[plr_ctl[p]].on) continue;

        // player 1 gone: home
        if (p == 0) { go_home(); return; }

        // close the gap
        for (int q = p; q < 3; q++) plr_ctl[q] = plr_ctl[q + 1];

        // one fewer
        plr_ctl[3] = -1; nhum--;
    }

    // each controller
    for (int i = 0; i < NCTL; i++) {

        // is it playing already? which player?
        int pl = -1;

        // look it up
        for (int p = 0; p < nhum; p++) if (plr_ctl[p] == i) pl = p;

        // player 1: OK starts, BACK goes home
        if (pl == 0) {

            // start the game
            if (pad_ok(&cpad[i])) { players_sync(); ctl_tell_all(); select_game(g_pick == G_KART ? MODE_KART : MODE_BRAWL); return; }

            // home
            if (pad_back(&cpad[i])) { go_home(); return; }
        }

        // someone else, not playing yet: OK joins
        else if (pl < 0 && ctls[i].on && (cpad[i].press & BT_18) && nhum < 3) { plr_ctl[nhum++] = i; players_sync(); ctl_tell_all(); }

        // someone else, playing: BACK leaves
        else if (pl > 0 && pad_back(&cpad[i])) {

            // close the gap
            for (int q = pl; q < 3; q++) plr_ctl[q] = plr_ctl[q + 1];

            // one fewer
            plr_ctl[3] = -1; nhum--; players_sync(); ctl_tell_all();
        }
    }
}


// a game running on a controller: waits for it if it drops out (the TV says so), home only after EXT_WAIT_MS
static void ext_update(void) {

    // no controller at all: home
    if (g_check_ctl < 0) { go_home(); return; }

    // it is there: nothing to do
    if (ctls[g_check_ctl].on) { g_ext_off_since = 0; return; }

    // it just dropped out: start waiting
    uint64_t now = time_us_64(); if (g_ext_off_since == 0) g_ext_off_since = now;

    // gone for too long: home
    if (now - g_ext_off_since > (uint64_t)EXT_WAIT_MS * 1000u) { g_ext_off_since = 0; go_home(); }
}


// what the TV should show over the screen: 0 = nothing, 1 = "Please wait", 2 = waiting for a controller to come back
static int wait_kind(void) {

    // a controller game whose controller dropped out
    if (g_mode == MODE_EXT && g_ext_off_since != 0) return 2;

    // just changed screen
    return time_us_64() < g_wait_until ? 1 : 0;
}

// right after a change of screen: nobody's buttons or stick count (so a press meant for the old screen
// can't do something on the new one)
static void inputs_block(void) {

    // every controller, the shared menu pad and every player
    for (int i = 0; i < NCTL; i++) cpad[i] = (pad_t){ 0 };

    // the shared menu pad
    mpad = (pad_t){ 0 };

    // every player
    for (int p = 0; p < 4; p++) ppad[p] = (pad_t){ 0 };
}

// racing or fighting and a person's controller dropped out: pause, and say whose
static void dropout_check(void) {

    // only during a race or a fight, and not already paused
    if (g_paused || !((g_mode == MODE_KART && g_sub == KS_RACE) || (g_mode == MODE_BRAWL && g_sub == BS_FIGHT))) return;

    // each person
    for (int p = 0; p < nhum; p++) {

        // their controller is there: fine
        if (plr_ctl[p] < 0 || ctls[plr_ctl[p]].on) continue;

        // pause, with the reason
        pause_open(); g_pause_why = p + 1;

        // tell the serial monitor
        printf("# P%d's controller dropped out: paused\n", p + 1);

        // once is enough
        return;
    }
}


// ====================== PAUSE BUTTON AND PAUSE MENU (button on the console's own breadboard) ===================================

// sets up the button: input with the internal pull-up (pressed reads 0)
static void hub_btn_init(void) {

    // claim the pin
    gpio_init(HUB_BTN_PIN);

    // it is an input
    gpio_set_dir(HUB_BTN_PIN, GPIO_IN);

    // pulled up: released reads 1, pressed (shorted to GND) reads 0
    gpio_pull_up(HUB_BTN_PIN);
}


// true in pico kart / brawl arena, where the pause menu also offers QUIT TO SELECTION
static bool pause_has_select(void) {

    // the two games the console runs itself, and Guitar Zero (back to its song selection)
    return g_mode == MODE_KART || g_mode == MODE_BRAWL || (g_mode == MODE_EXT && g_pick == G_RUSH);
}


// opens the pause menu on whatever screen is showing (not on HOME)
static void pause_open(void) {

    // the home screen: nothing to do
    if (g_mode == MODE_HOME) return;

    // stop the screen underneath (the PAUSE button; a dropped controller sets its own reason after this)
    g_paused = true; g_pause_why = 0;

    // a 3-2-1 countdown that was running stops (it starts again on the next RESUME)
    g_count_until = 0;

    // RESUME highlighted first
    g_pause_sel = 0;

    // RESUME, QUIT TO SELECTION, QUIT TO HOME in kart / brawl; RESUME, QUIT TO HOME elsewhere
    g_pause_n = pause_has_select() ? 3 : 2;

    // tell the serial monitor
    printf("# PAUSE\n");
}


// carries out the highlighted option (0 = resume, then quit to selection if offered, last = quit to home)
static void pause_choose(int sel) {

    // every option closes the menu
    g_paused = false;

    // RESUME in a race or fight: hold everything still for a 3, 2, 1 countdown so players can find their place
    if (sel == 0 && ((g_mode == MODE_KART && g_sub == KS_RACE) || (g_mode == MODE_BRAWL && g_sub == BS_FIGHT))) { g_count_until = time_us_64() + 3000000u; printf("# RESUME: 3, 2, 1\n"); }

    // RESUME: carry on where it stopped
    if (sel == 0) return;

    // QUIT TO SONG SELECTION: Guitar Zero goes back to its song list (on the controller)
    if (sel == 1 && g_pause_n == 3 && g_mode == MODE_EXT) { g_ext_act++; printf("# Guitar Zero: back to song selection\n"); return; }

    // QUIT TO SELECTION: kart → choose vehicles again, brawl → choose fighters again
    if (sel == 1 && g_pause_n == 3) { picks_start(g_mode == MODE_KART ? KS_VEHICLE : BS_CHAR); return; }

    // QUIT TO HOME
    go_home();
}

// runs the pause menu for one game step: stick up / down moves, OK picks, BACK resumes
// paused because a player's controller dropped out: that controller's slot (-1 = paused by the PAUSE button)
static int pause_dropped_ctl(void) {
    // the player whose controller dropped out, and their controller
    return (g_pause_why > 0 && g_pause_why <= nhum) ? plr_ctl[g_pause_why - 1] : -1;
}

// the controller that dropped out is connected again
static bool pause_dropped_back(void) {

    // its slot
    int dc = pause_dropped_ctl();

    // back on
    return dc >= 0 && ctls[dc].on;
}


static void pause_update(void) {

    // up moves to the option above (-1), down to the one below (+1)
    int d = -menu_dir_y();

    // move, staying inside the list
    if (d) g_pause_sel = (g_pause_sel + d + g_pause_n) % g_pause_n;

    // a dropped controller: only that controller, once it is back, may RESUME (anyone may still quit)
    int dc = pause_dropped_ctl();

    // resuming is allowed by this pad press (OK on RESUME, or BACK)
    bool may_resume = dc < 0 || pause_dropped_back();

    // OK on RESUME: from the dropped controller only (when there is one)
    if (menu_ok() && g_pause_sel == 0) { if (dc < 0 || (may_resume && pad_ok(&cpad[dc]))) pause_choose(0); }

    // OK on a quit option: anyone
    else if (menu_ok()) pause_choose(g_pause_sel);

    // BACK: resume (the same rule)
    else if (dc < 0 ? menu_back() : (may_resume && pad_back(&cpad[dc]))) pause_choose(0);
}


// watches the pause button (called every 1 ms): a press pauses, another press resumes
static void pause_check(uint64_t now) {

    // how many loops (ms) in a row it has read pressed, and whether this press already acted
    static int down_ms = 0; static bool acted = false;

    // released: reset for the next press
    if (gpio_get(HUB_BTN_PIN)) { down_ms = 0; acted = false; return; }

    // pressed, but not steady for long enough yet (bounce), or this press already acted
    if (++down_ms < HUB_DEBOUNCE_MS || acted) return;

    // act only once per press
    acted = true;

    // not paused: pause; paused: resume
    if (!g_paused) pause_open(); else if (pause_dropped_ctl() < 0) pause_choose(0);
}


// a page just (re)connected: send everything it needs to draw the current screen
static void send_hello(void) {

    // the screen
    send_state();

    // course select: the course outlines
    if (g_mode == MODE_KART && g_sub == KS_COURSE) kart_send_previews();

    // racing: the course and racers again, then the center line
    if (g_mode == MODE_KART && g_sub == KS_RACE) trk_stream_i = -1;

    // kart results: send them again
    if (g_mode == MODE_KART && g_sub == KS_RESULTS) kart_send_results();

    // stage select: the stage layouts
    if (g_mode == MODE_BRAWL && g_sub == BS_STAGE) brawl_send_previews();

    // fighting: the stage and fighters again
    if (g_mode == MODE_BRAWL && g_sub == BS_FIGHT) brawl_send_setup();

    // brawl results: send them again
    if (g_mode == MODE_BRAWL && g_sub == BS_RESULTS) brawl_send_results();
}


// one game step (60 per second): read the controllers, run the screen, send what changed
static void game_step(uint32_t step) {

    // the screen before this step (to spot changes)
    int om = g_mode, os = g_sub, oc = g_cursor, onh = nhum, ock = g_check_ctl, opz = g_paused, ops = g_pause_sel;

    // the home screen's top bar and controller guide before this step
    int ohr = g_home_row, oht = g_top_sel, ohp = g_help;

    // the countdown and whether a dropped controller is back, before this step
    int ocd = count_left(), opb = pause_dropped_back();

    // each person's choices before this step
    int opk = pick[0] | pick[1] << 4 | pick[2] << 8, ord = ready[0] | ready[1] << 1 | ready[2] << 2;

    // copy the controllers' input into pads
    inputs_step();

    // just changed screen: ignore everyone's input for a moment
    if (time_us_64() < g_wait_until) inputs_block();

    // racing / fighting: pause if someone's controller dropped out
    dropout_check();

    // what the "please wait" note showed when the page was last told
    static int wt_sent = 0;

    // a controller game: tell its controller at once when it must freeze, unfreeze or go back to song selection
    { static int last_pz = -1, last_act = -1; int pz = (g_check_ctl >= 0) ? ctl_paused_for(g_check_ctl) : 0; if (pz != last_pz || g_ext_act != last_act) { last_pz = pz; last_act = g_ext_act; ctl_tell_all(); } }

    // paused: only the pause menu runs (races, fights and timers stand still)
    if (g_paused) pause_update();

    // counting 3, 2, 1 after RESUME: the race / fight stays frozen
    else if (time_us_64() < g_count_until) { }

    // run the active screen
    else if (g_mode == MODE_HOME) home_update();

    // controller check
    else if (g_mode == MODE_CHECK) check_update();

    // lobby
    else if (g_mode == MODE_LOBBY) lobby_update();

    // a controller's own game
    else if (g_mode == MODE_EXT) ext_update();

    // pico kart
    else if (g_mode == MODE_KART) kart_update();

    // brawl arena
    else if (g_mode == MODE_BRAWL) brawl_update();

    // a new screen (or the pause menu opened / closed): ignore input for a moment while the TV catches up
    if (g_mode != om || g_sub != os || g_paused != opz) g_wait_until = time_us_64() + (uint64_t)WAIT_MS * 1000u;

    // something changed: tell the page now (and twice a second anyway, in case a message was missed)
    bool changed = g_mode != om || g_sub != os || g_cursor != oc || nhum != onh || g_check_ctl != ock || (pick[0] | pick[1] << 4 | pick[2] << 8) != opk || (ready[0] | ready[1] << 1 | ready[2] << 2) != ord || g_paused != opz || g_pause_sel != ops || wait_kind() != wt_sent || g_home_row != ohr || g_top_sel != oht || g_help != ohp || count_left() != ocd || pause_dropped_back() != opb;

    // send it
    if (changed || step % 30 == 0) { send_state(); wt_sent = wait_kind(); }

    // the screen changed: the controllers hear about it at once (LED color, game to run)
    if (g_mode != om) ctl_tell_all();

    // and twice a second anyway
    else if (step % 30 == 15) ctl_tell_all();

    // choosing a course or stage: send the outlines again every 3 s while the outbox is empty (a stalled link may have dropped them)
    if (step % 180 == 90 && outq_len == 0) { if (g_mode == MODE_KART && g_sub == KS_COURSE) kart_send_previews(); else if (g_mode == MODE_BRAWL && g_sub == BS_STAGE) brawl_send_previews(); }

    // racing: a frame every FRAME_DIV steps
    if (g_mode == MODE_KART && g_sub == KS_RACE) { if (step % FRAME_DIV == 0) kart_send_frame(); }

    // fighting: a frame every FRAME_DIV steps
    else if (g_mode == MODE_BRAWL && g_sub == BS_FIGHT) { if (step % FRAME_DIV == 0) brawl_send_frame(); }

    // other screens: the controller dock, 10 times a second
    else if (step % 6 == 1) send_controllers();
}



// ====================== TINY DHCP SERVER (gives the laptop an IP address on the Pico's network) ===================================

// dhcp server listens on UDP port 67
#define DHCP_SERVER_PORT 67

// dhcp clients listen on UDP port 68
#define DHCP_CLIENT_PORT 68

// up to 8 devices can get an address (laptop, 3 controllers, phones, ...)
#define DHCP_MAX_CLIENTS 8

// first address handed out: 192.168.AP_SUBNET.16 (for controllers)
#define DHCP_FIRST_HOST  16

// mac addresses that already have an address (index = host offset)
static uint8_t dhcp_macs[DHCP_MAX_CLIENTS][6];

// udp "socket" for DHCP
static struct udp_pcb *dhcp_pcb;

// finds (or assigns) the host number for a device's MAC address; -1 if the table is full
static int dhcp_slot_for(const uint8_t *mac) {

    // first look for this MAC in the table
    for (int i = 0; i < DHCP_MAX_CLIENTS; i++) if (memcmp(dhcp_macs[i], mac, 6) == 0) return i;

    // otherwise take the first empty slot (all zeros)
    for (int i = 0; i < DHCP_MAX_CLIENTS; i++) {

        // an all-zero MAC means the slot is free
        static const uint8_t zero[6] = { 0 };

        // free slot found: store the MAC and use it
        if (memcmp(dhcp_macs[i], zero, 6) == 0) { memcpy(dhcp_macs[i], mac, 6); return i; }
    }

    // no room left
    return -1;
}


// called by lwIP when a DHCP request arrives from a device joining the network
static void dhcpd_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {

    // room for the incoming message (DHCP messages are at most ~548 bytes)
    uint8_t req[548];

    // copy the packet out of lwIP's buffer
    u16_t len = pbuf_copy_partial(p, req, sizeof req, 0);

    // give the buffer back to lwIP right away
    pbuf_free(p);

    // ignore anything too short to be DHCP or not a request (op 1) or missing the magic cookie
    if (len < 244 || req[0] != 1 || req[236] != 99 || req[237] != 130 || req[238] != 83 || req[239] != 99) return;

    // message type (option 53): 1 = DISCOVER, 3 = REQUEST
    int msg_type = 0;

    // address the device asks for (option 50), if any
    uint8_t want[4] = { 0, 0, 0, 0 };

    // walk through the options that start at byte 240
    for (int i = 240; i + 1 < len && req[i] != 255; ) {

        // option 0 is padding: skip one byte
        if (req[i] == 0) { i++; continue; }

        // option 53 = message type
        if (req[i] == 53) msg_type = req[i + 2];

        // option 50 = requested IP address
        if (req[i] == 50 && req[i + 1] == 4) memcpy(want, &req[i + 2], 4);

        // jump to the next option: code byte + length byte + data
        i += 2 + req[i + 1];
    }

    // only DISCOVER and REQUEST need an answer
    if (msg_type != 1 && msg_type != 3) return;

    // find this device's host number from its MAC (bytes 28-33)
    int slot = dhcp_slot_for(&req[28]);

    // table full → ignore
    if (slot < 0) return;

    // the address we hand out: 192.168.AP_SUBNET.(16 + slot)
    uint8_t yours[4] = { 192, 168, AP_SUBNET, (uint8_t)(DHCP_FIRST_HOST + slot) };

    // our own address (the Pico): 192.168.AP_SUBNET.1
    uint8_t ours[4] = { 192, 168, AP_SUBNET, 1 };

    // reply type: OFFER (2) for DISCOVER, ACK (5) for REQUEST
    uint8_t reply_type = (msg_type == 1) ? 2 : 5;

    // if the device asks for a different address than ours to give, say NAK (6) so it starts over
    if (msg_type == 3 && want[0] != 0 && memcmp(want, yours, 4) != 0) reply_type = 6;

    // reply buffer, starting all zeros
    uint8_t r[300];

    // clear it
    memset(r, 0, sizeof r);

    // op = 2 (reply), htype = 1 (Ethernet), hlen = 6 (MAC length)
    r[0] = 2; r[1] = 1; r[2] = 6;

    // copy the transaction ID (bytes 4-7) so the device matches our reply
    memcpy(&r[4], &req[4], 4);

    // copy the flags (bytes 10-11), e.g. "please broadcast the reply"
    memcpy(&r[10], &req[10], 2);

    // yiaddr (bytes 16-19) = the address we give (left zero in a NAK)
    if (reply_type != 6) memcpy(&r[16], yours, 4);

    // siaddr (bytes 20-23) = our address
    memcpy(&r[20], ours, 4);

    // chaddr (bytes 28-43) = the device's MAC, copied back
    memcpy(&r[28], &req[28], 16);

    // magic cookie that marks DHCP options (99.130.83.99)
    r[236] = 99; r[237] = 130; r[238] = 83; r[239] = 99;

    // options start at byte 240
    int o = 240;

    // option 53: message type (OFFER / ACK / NAK)
    r[o++] = 53; r[o++] = 1; r[o++] = reply_type;

    // option 54: server identifier = our address
    r[o++] = 54; r[o++] = 4; memcpy(&r[o], ours, 4); o += 4;

    // the rest only goes in OFFER and ACK
    if (reply_type != 6) {
        // option 51: lease time = 86400 s (one day)
        r[o++] = 51; r[o++] = 4; r[o++] = 0x00; r[o++] = 0x01; r[o++] = 0x51; r[o++] = 0x80;

        // option 1: subnet mask 255.255.255.0
        r[o++] = 1; r[o++] = 4; r[o++] = 255; r[o++] = 255; r[o++] = 255; r[o++] = 0;

        // option 3: router = our address
        r[o++] = 3; r[o++] = 4; memcpy(&r[o], ours, 4); o += 4;
    }

    // option 255: end of options
    r[o++] = 255;

    // get an lwIP buffer big enough for the reply
    struct pbuf *out = pbuf_alloc(PBUF_TRANSPORT, sizeof r, PBUF_RAM);

    // out of memory → give up on this reply (the device will retry)
    if (!out) return;

    // copy our reply into it
    memcpy(out->payload, r, sizeof r);

    // send it to everyone on the network (the device has no address yet), port 68, on the AP interface
    udp_sendto_if(pcb, out, IP_ADDR_BROADCAST, DHCP_CLIENT_PORT, &cyw43_state.netif[CYW43_ITF_AP]);

    // free our buffer
    pbuf_free(out);
}


// starts the DHCP server
static void dhcpd_start(void) {
    // create a UDP "socket"
    dhcp_pcb = udp_new();

    // listen on port 67 on any of our addresses
    udp_bind(dhcp_pcb, IP_ANY_TYPE, DHCP_SERVER_PORT);

    // call dhcpd_recv for every DHCP message
    udp_recv(dhcp_pcb, dhcpd_recv, NULL);
}




// ====================== WEB PAGE (the TV screen: the same page as console.html) ===================================

// the whole page: HTML layout, CSS looks, JavaScript screens (one line of the page per C string)
static const char PAGE[] =
    // tell the browser this is an HTML5 page
    "<!doctype html><html><head><meta charset='utf-8'>"

    // make it fit any screen
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"

    // tab title, then the styles
    "<title>PicoStation Console</title><style>"

    // color tokens (dark theme) and the four player colors
    ":root{--bg:#07080c;--pan:#11141b;--pan2:#181c26;--line:#272d3a;--tx:#e8ebf2;--mut:#8a92a6;--acc:#f2c94c;--p0:#3d8bff;--p1:#ff4d5e;--p2:#3ddc84;--p3:#ffc83d}"

    // the game fills the window, no scrolling
    "html,body{height:100%}body{margin:0;font:15px/1.45 system-ui,-apple-system,'Segoe UI',sans-serif;background:var(--bg);color:var(--tx);overflow:hidden;display:flex;flex-direction:column;user-select:none}"

    // page buttons (the games are played on the controller)
    "button{font:inherit;font-weight:600;border:1px solid #39404f;border-radius:6px;padding:6px 12px;background:#1d222d;color:var(--tx);cursor:pointer}button:hover{background:#272d3a}"

    // top bar
    "#top{display:flex;align-items:center;gap:14px;padding:8px 16px;background:#040508;border-bottom:1px solid var(--line);z-index:5}#top h1{font-size:15px;margin:0;letter-spacing:.14em;font-weight:800}"

    // screen name and the connection dot
    "#where{flex:1;color:var(--mut);font-size:14px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}#dot{width:10px;height:10px;border-radius:50%;background:#e0a030}"

    // game area: canvas underneath, screens on top
    "#stage{flex:1;position:relative;min-height:0;overflow:hidden}#cv{position:absolute;inset:0;width:100%;height:100%;display:block}"

    // one screen layer (only one shown)
    ".scr{position:absolute;inset:0;display:none;flex-direction:column;align-items:center;justify-content:center;gap:16px;padding:20px;box-sizing:border-box}.scr.on{display:flex}"

    // pause menu: dims whatever is underneath, a panel with the options in the middle
    ".pz[hidden]{display:none}.pz{position:absolute;inset:0;z-index:50;background:rgba(5,6,10,.72);display:flex;align-items:center;justify-content:center;backdrop-filter:blur(3px)}.pzp{background:var(--pan);border:1px solid var(--line);border-radius:14px;padding:28px 34px;min-width:360px;display:flex;flex-direction:column;gap:10px}.pzp h2{margin:0 0 4px;font-size:30px;letter-spacing:.12em;text-align:center}.pzo{padding:12px 18px;border:2px solid var(--line);border-radius:9px;font-size:18px;font-weight:700;color:var(--mut)}.pzo.on{border-color:var(--acc);color:var(--tx);background:var(--pan2)}.pzn{font-size:13px;color:var(--mut);text-align:center;margin:6px 0 0}.pzp.drop{border:3px solid #ff4d5e;box-shadow:0 0 0 6px rgba(255,77,94,.18),0 24px 70px rgba(0,0,0,.6);min-width:min(640px,92vw)}.pzd{display:none;text-align:center;margin:0 0 6px}.pzp.drop .pzd{display:block}.pzd .pi{display:inline-flex;align-items:center;justify-content:center;width:64px;height:64px;border-radius:50%;background:rgba(255,77,94,.15);border:3px solid #ff4d5e;color:#ff4d5e;font-size:40px;font-weight:900;animation:pzb 1.1s ease-in-out infinite}.pzd b{display:block;margin-top:10px;font-size:34px;letter-spacing:.06em;color:#ff4d5e;line-height:1.15}.pzd span{display:block;margin-top:8px;font-size:19px;color:#ffd6db;font-weight:600}.pzp.drop h2{font-size:18px;color:var(--mut)}@keyframes pzb{50%{transform:scale(1.12);box-shadow:0 0 22px rgba(255,77,94,.6)}}.pzp.back{border:3px solid #3ddc84;box-shadow:0 0 0 6px rgba(61,220,132,.16),0 24px 70px rgba(0,0,0,.6);min-width:min(640px,92vw)}.pzp.back .pzd{display:block}.pzp.back .pzd .pi{border-color:#3ddc84;color:#3ddc84;background:rgba(61,220,132,.15);animation:none}.pzp.back .pzd b{color:#3ddc84}.pzp.back .pzd span{color:#d4f7e2}.pzp.back h2{font-size:18px;color:var(--mut)}.pzo.dis{opacity:.45;border-style:dashed}"

    // the 3-2-1 countdown: greys out the frozen picture, small number near the top
    ".cdw{position:absolute;inset:0;z-index:49;backdrop-filter:grayscale(1) brightness(.55);-webkit-backdrop-filter:grayscale(1) brightness(.55);background:rgba(5,6,10,.25);display:flex;justify-content:center;align-items:flex-start;pointer-events:none}.cdw[hidden]{display:none}.cdc{margin-top:7vh;display:flex;flex-direction:column;align-items:center;gap:2px;background:rgba(10,12,18,.82);border:2px solid var(--acc);border-radius:16px;padding:10px 30px 12px;box-shadow:0 12px 40px rgba(0,0,0,.5)}.cdc small{font-size:13px;font-weight:800;letter-spacing:.2em;color:var(--mut)}.cdc b{font-size:64px;line-height:1;font-weight:900;color:var(--acc)}.cdc b.pop{animation:cdp .9s ease-out}@keyframes cdp{0%{transform:scale(1.6);opacity:0}30%{transform:scale(1);opacity:1}100%{transform:scale(.92);opacity:1}}"

    // "please wait" note: a small card in the middle while the console switches screens or waits for a controller
    ".pw{position:absolute;inset:0;z-index:45;display:flex;align-items:center;justify-content:center;pointer-events:none;background:rgba(5,6,10,.45)}.pw[hidden]{display:none}.pwc{background:var(--pan);border:1px solid var(--line);border-radius:12px;padding:18px 28px;font-size:20px;font-weight:700;display:flex;gap:14px;align-items:center;max-width:620px}.pwc small{display:block;font-size:13px;color:var(--mut);font-weight:500;margin-top:4px}.spin{width:22px;height:22px;border-radius:50%;border:3px solid var(--line);border-top-color:var(--acc);animation:sp .8s linear infinite;flex:none}@keyframes sp{to{transform:rotate(360deg)}}@media (prefers-reduced-motion:reduce){.spin{animation:none}}"

    // big titles and grey subtitles
    ".big{font-size:40px;font-weight:800;letter-spacing:.06em;margin:0;text-align:center}.sub{color:var(--mut);font-size:15px;text-align:center;margin:0}"

    // a row of selectable cards
    ".row{display:flex;gap:16px;flex-wrap:wrap;justify-content:center;max-width:1300px}"

    // one card
    ".card{background:var(--pan);border:2px solid var(--line);border-radius:14px;padding:14px;box-sizing:border-box;transition:transform .12s,border-color .12s,box-shadow .12s;text-align:center}"

    // the card under the cursor
    ".card.sel{border-color:var(--acc);transform:translateY(-6px) scale(1.04);box-shadow:0 12px 30px rgba(242,201,76,.18)}"

    // card titles and text
    ".card h2{margin:6px 0 2px;font-size:20px;letter-spacing:.04em}.card p{margin:0;color:#aab2c3;font-size:13px}"

    // stat bars on cards
    ".st{display:grid;grid-template-columns:auto 1fr;gap:3px 8px;margin-top:10px;font-size:12px;text-align:left;color:#aab2c3;align-items:center}.bar{height:7px;border-radius:4px;background:#232937;overflow:hidden}.bar i{display:block;height:100%;background:var(--acc)}"

    // key hints at the bottom of screens
    ".hint{position:absolute;bottom:14px;left:0;right:0;text-align:center;color:var(--mut);font-size:14px}.k{display:inline-block;border:1px solid #444c5e;border-radius:5px;padding:0 6px;margin:0 3px;font-weight:700;color:#d6dbe6;font-size:12px}"

    // controller check panel on the menu
    "#ctl{display:flex;gap:22px;align-items:center;background:var(--pan);border:1px solid var(--line);border-radius:12px;padding:10px 18px}#ctl .b{width:58px;height:30px;border-radius:7px;border:2px solid #444c5e;display:flex;align-items:center;justify-content:center;font-size:11px;font-weight:700;color:#9aa3b5}#ctl .b.dn{background:var(--acc);color:#111;border-color:var(--acc)}"

    // results tables
    "table.res{border-collapse:collapse;min-width:min(620px,92vw);font-size:17px}table.res td,table.res th{padding:9px 14px;border-bottom:1px solid var(--line);text-align:left}table.res th{color:var(--mut);font-size:13px;font-weight:600}table.res tr.me td{background:#1b2232}"

    // colored dot before a racer name
    ".cdot{display:inline-block;width:12px;height:12px;border-radius:50%;margin-right:8px;vertical-align:middle}"

    // small print
    ".inf{color:var(--mut);font-size:13px;max-width:560px}"

    // player badges on the choose cards (P1 / P2 / P3, solid when ready)
    ".badges{display:flex;gap:6px;justify-content:center;min-height:24px;margin-top:8px}.pb{font-size:12px;font-weight:800;padding:2px 8px;border-radius:999px;border:2px solid;letter-spacing:.04em}.pb.rd{color:#0b0d12}"

    // home tiles (five games)
    ".tile{width:236px;background:var(--pan);border:2px solid var(--line);border-radius:16px;padding:12px;box-sizing:border-box;transition:transform .12s,border-color .12s,box-shadow .12s}.tile.sel{border-color:var(--acc);transform:translateY(-8px) scale(1.04);box-shadow:0 14px 34px rgba(242,201,76,.2)}.tile h2{margin:8px 0 2px;font-size:20px;letter-spacing:.05em}.tile p{margin:0;color:#aab2c3;font-size:13px}.need{display:flex;align-items:center;gap:6px;margin-top:8px;font-size:12px;color:#c9d0db}.need i{width:9px;height:9px;border-radius:50%;background:#5a6072;display:inline-block}.need i.ok{background:#3ddc84}"

    // controller dock along the bottom (the three controllers, live)
    "#dock{position:absolute;left:0;right:0;bottom:0;display:none;gap:14px;justify-content:center;padding:12px;background:linear-gradient(transparent,rgba(0,0,0,.65));z-index:4}#dock.on{display:flex}.dc{display:flex;gap:12px;align-items:center;background:rgba(17,20,27,.92);border:1px solid var(--line);border-radius:12px;padding:8px 14px;min-width:250px}.dc.off{opacity:.45}.dc b{font-size:14px;letter-spacing:.05em}.dc small{display:block;color:var(--mut);font-size:12px}.lt{display:flex;gap:4px;margin-top:4px}.lt i{width:16px;height:8px;border-radius:3px;background:#2a3040;display:inline-block}.lt i.dn{background:var(--acc)}.pt{font-weight:800;font-size:12px;padding:2px 8px;border-radius:999px;color:#0b0d12}"

    // controller check card and lobby seats
    ".chk{display:flex;gap:28px;align-items:center;background:var(--pan);border:1px solid var(--line);border-radius:18px;padding:22px 30px}.seat{width:250px;height:170px;border-radius:16px;border:2px dashed #39404f;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:6px;color:var(--mut)}.seat.on{border-style:solid;color:var(--tx);background:var(--pan)}.seat b{font-size:28px}"

    // a game running on a controller: its own page fills the screen
    "#extf{position:absolute;inset:0;width:100%;height:100%;border:0;background:#000}#extbar{position:absolute;left:12px;bottom:12px;background:rgba(4,5,8,.8);border:1px solid var(--line);border-radius:8px;padding:6px 12px;font-size:13px;color:#c9d0db;z-index:3}#extbar a{color:var(--acc)}"

    // message pop-up (wrong controller, controller lost)
    "#pop{position:absolute;top:18px;left:50%;transform:translateX(-50%);background:#2a1418;border:1px solid #ff4d5e;color:#ffd6db;border-radius:10px;padding:10px 18px;font-weight:600;display:none;z-index:6}"

    // logo next to the name in the top bar, and the big one on the home screen
    ".brand{display:flex;align-items:center;gap:10px}.logo{display:inline-flex}.logo svg{display:block}#top .logo svg{width:31px;height:30px}.hero .logo{display:block}.hero .logo svg{display:inline-block;width:92px;height:90px;filter:drop-shadow(0 6px 18px rgba(61,220,132,.12))}"

    // connection status in the top bar: green good, orange poor, red disconnected
    "#cst{display:flex;align-items:center;gap:8px;font-size:14px;font-weight:600;white-space:nowrap}#cst i{width:10px;height:10px;border-radius:50%;background:currentColor;box-shadow:0 0 8px currentColor}#cst.good{color:#3ddc84}#cst.poor{color:#e0a030}#cst.off{color:#ff4d5e}"

    // top bar buttons: highlighted when the controller stick is on them
    "#top button{transition:box-shadow .12s,border-color .12s}#top button.sel{border-color:var(--acc);box-shadow:0 0 0 3px rgba(242,201,76,.35);background:#2a2f3c}"

    // home screen: logo and title, welcome line, how-to lines, hint under the tiles
    "#s_home{padding-bottom:96px}.hero{display:flex;align-items:baseline;gap:20px}.hero .big{font-size:58px;letter-spacing:.04em}.welcome{font-size:24px;font-weight:700;margin:-4px 0 0;color:#dfe3ec}.howto{margin:0;padding:0;list-style:none;color:var(--mut);font-size:15px;text-align:left}.howto li{margin:3px 0}.howto b{color:var(--tx)}.tophint{font-size:13px}"

    // home tiles: the multiplayer note
    ".tile .mp{margin-top:6px;color:var(--acc);font-size:12px;font-weight:700;letter-spacing:.05em}"

    // controller dock: the connection status line
    ".dc .q{display:flex;align-items:center;gap:6px;font-weight:600}.dc .q i{width:8px;height:8px;border-radius:50%;background:currentColor}.dc .q.g{color:#3ddc84}.dc .q.p{color:#e0a030}"

    // controller guide pop-up: panel, page tabs, one card per controller
    ".gd{position:absolute;inset:0;z-index:48;background:rgba(5,6,10,.78);display:flex;align-items:center;justify-content:center;backdrop-filter:blur(3px)}.gd[hidden]{display:none}.gdp{background:var(--pan);border:1px solid var(--line);border-radius:18px;width:min(1180px,94vw);max-height:96%;overflow:auto;padding:18px 22px;box-sizing:border-box;box-shadow:0 24px 60px rgba(0,0,0,.5)}.gdh{display:flex;align-items:center;gap:12px}.gdh h2{margin:0;font-size:22px;letter-spacing:.04em;flex:1}"

    // controller guide: page tabs
    ".gdt{display:flex;gap:6px;flex-wrap:wrap;margin:10px 0}.gdt button{background:#151922;border-color:#2c3342;color:var(--mut)}.gdt button.on{background:#2a2f3c;border-color:var(--acc);color:var(--tx)}"

    // controller guide: page heading, then one row per controller (breadboard drawing, then what each part does)
    ".gdi{color:var(--mut);margin:0 0 10px;font-size:14px}.gdb{display:flex;flex-direction:column;gap:8px}.gc{display:flex;flex-wrap:wrap;gap:4px 18px;align-items:center;background:var(--pan2);border:1px solid var(--line);border-radius:12px;padding:6px 12px}.gc.no{opacity:.45}.gc .art{flex:1 1 330px;max-width:350px}.gc .txt{flex:1 1 300px}.gc h3{margin:0 0 4px;font-size:15px;letter-spacing:.06em}.gc svg{width:100%;height:auto;display:block}.gc ul{list-style:none;margin:0;padding:0;font-size:13.5px}.gc li{display:flex;gap:8px;align-items:flex-start;margin:2px 0;line-height:1.3}.gc li i{flex:none;width:12px;height:12px;border-radius:50%;margin-top:3px;border:1px solid #5d6577}.gc li.off{color:#5d6577}"

    // controller guide: notes and the hint line at the bottom
    ".gdn{margin:14px 0 0;padding:10px 14px;border-radius:10px;background:#141821;color:#c9d0db;font-size:13.5px}.gdf{margin-top:12px;text-align:center;color:var(--mut);font-size:13px}"

    // end of styles; top bar
    "</style></head><body><div id='top'><div class='brand'><span class='logo'></span><h1>PicoStation Console</h1></div><span id='where'>Connecting</span><span id='cst' class='off'><i></i><b>Connection Status: Disconnected</b></span><button id='tb0' onclick='guideSet(1)'>Controller Guide</button><button id='tb1' onclick='fullScr()'>Full Screen</button></div>"

    // game area: canvas, then the screens
    "<div id='stage'><canvas id='cv'></canvas>"

    // home: the five games
    "<div class='scr' id='s_home'><div class='hero'><span class='logo'></span><p class='big'>PicoStation</p></div><p class='welcome'>Welcome Player</p><ul class='howto'><li>- Use any controller thumbstick to scroll through the games</li><li>- When you want to select a game, press the <b>OK</b> button on your controller</li></ul><div class='row' id='tiles'></div><p class='sub tophint'>Push the thumbstick up for the <b>Controller Guide</b> and <b>Full Screen</b> buttons</p></div>"

    // controller check: pick up the right controller
    "<div class='scr' id='s_check'><p class='big' id='chk_t'>PICK UP THE CONTROLLER</p><div class='chk'><canvas id='chk_c' width='420' height='260' style='width:420px;height:260px'></canvas><div style='max-width:380px'><p style='font-size:22px;font-weight:700;margin:0 0 8px' id='chk_h'></p><p class='sub' style='text-align:left' id='chk_s'></p></div></div><div class='hint'><span class='k'>BACK</span> back to home</div></div>"

    // lobby: up to three people
    "<div class='scr' id='s_lobby'><p class='big' id='lob_t'>PLAYERS</p><p class='sub'>Other controllers: press OK to join, BACK to leave</p><div class='row' id='seats'></div><div class='hint' style='bottom:110px'><span class='k'>P1 OK</span> start · <span class='k'>P1 BACK</span> back to home</div></div>"

    // a game running on a controller (bowling or guitar): its own page
    "<div class='scr' id='s_ext' style='padding:0'><iframe id='extf' title='controller game' allow='autoplay; fullscreen'></iframe><div id='extbar'></div></div>"

    // kart: choose vehicles
    "<div class='scr' id='s_kveh'><p class='big'>CHOOSE YOUR VEHICLE</p><p class='sub'>Everyone uses their own stick, OK = ready</p><div class='row' id='vehs'></div><div class='hint'><span class='k'>STICK</span> choose · <span class='k'>OK</span> ready · <span class='k'>BACK</span> not ready / back</div></div>"

    // kart: choose a course
    "<div class='scr' id='s_kcourse'><p class='big'>CHOOSE A COURSE</p><div class='row' id='courses'></div><div class='hint'><span class='k'>STICK</span> choose · <span class='k'>OK</span> race! · <span class='k'>BACK</span> back</div></div>"

    // kart: results
    "<div class='scr' id='s_kres'><p class='big' id='kres_t'>RESULTS</p><table class='res' id='kres'></table><div class='hint'><span class='k'>OK</span> race again · <span class='k'>BACK</span> vehicles · <span class='k'>PAUSE</span> menu</div></div>"

    // brawl: choose fighters
    "<div class='scr' id='s_bchar'><p class='big'>CHOOSE YOUR FIGHTER</p><p class='sub'>Everyone uses their own stick, OK = ready</p><div class='row' id='chars'></div><div class='hint'><span class='k'>STICK</span> choose · <span class='k'>OK</span> ready · <span class='k'>BACK</span> not ready / back</div></div>"

    // brawl: choose a stage
    "<div class='scr' id='s_bstage'><p class='big'>CHOOSE A STAGE</p><div class='row' id='stages'></div><div class='hint'><span class='k'>STICK</span> choose · <span class='k'>OK</span> fight! · <span class='k'>BACK</span> back</div></div>"

    // brawl: results
    "<div class='scr' id='s_bres'><p class='big' id='bres_t'>RESULTS</p><table class='res' id='bres'></table><div class='hint'><span class='k'>OK</span> fight again · <span class='k'>BACK</span> fighters · <span class='k'>PAUSE</span> menu</div></div>"

    // the controller guide pop-up (home page, then a page per game)
    "<div class='gd' id='gd' hidden><div class='gdp'><div class='gdh'><h2>CONTROLLER GUIDE</h2><button onclick='guideSet(0)'>Close</button></div><div class='gdt' id='gdt'></div><div id='gdx'></div><div class='gdf'><span class='k'>STICK</span> left / right: pages · <span class='k'>OK</span> or <span class='k'>BACK</span> close · or click a tab</div></div></div>"

    // the 3-2-1 countdown after RESUME: the frozen race / fight greyed out, the number near the top
    "<div class='cdw' id='cdw' hidden><div class='cdc'><small>GET READY</small><b id='cdn'>3</b></div></div>"

    // the pause menu (shown over any screen while the console is paused)
    "<div class='pz' id='pz' hidden><div class='pzp' id='pzp'><div class='pzd'><div class='pi' id='pzi'>!</div><b id='pzdt'></b><span id='pzds'></span></div><h2>PAUSED</h2><div id='pzl'></div><p class='pzn' id='pzn'></p></div></div>"

    // the "please wait" note (shown by the console while it switches screens or waits for a controller)
    "<div class='pw' id='pw' hidden><div class='pwc'><div class='spin'></div><div><span id='pwt'>Please wait</span><small id='pws'></small></div></div></div>"

    // race and fight draw on the canvas (empty layer)
    "<div class='scr' id='s_play'></div>"

    // the controller dock and the pop-up, then the end of the game area
    "<div id='dock'></div><div id='pop'></div></div>"

    // start of the script: shortcuts and constants
    "<script>const $=id=>document.getElementById(id);const NL=String.fromCharCode(10);const CR=String.fromCharCode(13);const PCOL=['#3d8bff','#ff4d5e','#3ddc84','#ffc83d'];const PLACE=['1st','2nd','3rd','4th'];"

    // vehicles (same order and stats as the Pico): name, speed, acceleration, weight, handling, grip, off-road
    "const VEH=[['Standard',3,3,3,3,3,3],['Speedster',5,2,2,2,3,2],['Buggy',2,4,3,3,4,5],['Hauler',4,1,5,2,4,3],['Scooter',2,5,1,5,2,3]];"

    // courses: name, difficulty, look (0 grass, 1 snow, 2 desert), description
    "const CRS=[['Meadow Loop','Easy',0,'Wide grassy loop'],['Frost Pass','Medium',1,'Slippery ice, longer'],['Dune Canyon','Hard',2,'Tight hairpins, longest']];"

    // fighters: name, color, speed, power, weight, range, quick move, heavy move
    "const FCH=[['Knight','#7fa8d9',3,4,3,4,'Sword slash','Overhead cleave'],['Brawler','#e0614f',4,3,3,1,'Jab combo','Rising uppercut'],['Pyro','#ff8a3d',3,3,3,5,'Flame burst','Fireball'],['Titan','#6f9a63',1,5,5,3,'Shoulder bash','Hammer smash'],['Volt','#f5d23c',5,2,1,3,'Shock kick','Lightning dash']];"

    // attack timing for drawing (s): [startup, active, recovery, reach x, height, radius] for quick and heavy (same as the Pico)
    "const ATK=[[[.06,.1,.18,1.1,.95,.9],[.28,.12,.34,1.5,1,1.1]],[[.03,.06,.1,.8,1,.6],[.18,.12,.3,.75,1.4,.85]],[[.05,.1,.2,1,.9,.8],[.25,.9,.3,.9,1,.5]],[[.08,.1,.2,.95,1,.9],[.45,.14,.45,1.4,.8,1.25]],[[.04,.08,.14,.9,.7,.7],[.15,.25,.25,.3,.9,.9]]];"

    // stages: name, difficulty, sky colors
    "const STG=[['Training Grounds','Simple',['#3c6fb0','#a7cbe8']],['Sky Towers','Medium',['#1d2a5c','#7d6fb8']],['Clockwork Ruins','Intricate',['#2a1a12','#8a5a34']]];"

    // game state from the console: screen, cursor, game, needed controller, players, choices
    "let G={m:-1,s:-1,c:0,g:0,need:3,ck:-1,ip:'',nh:1,pc:[-1,-1,-1],pk:[0,1,2],rd:[0,0,0],kc:0,bs:0},KP=[],BP=[],RACE=null,FIGHT=null,SCR='',CT=[],FX=[];"

    // controller kinds and the five games: name, controller kind, description
    "const KIND=['None','Bowling','Colors','Stick'];const GAMES=[['Pico Bowl',1,'Bowling Simulator of a 10-pin &amp; 10-frame game!',0],['Guitar Zero',2,'Rhythm Game. Play the notes in time!',0],['Color Recall',2,'Test your memory &amp; repeat the color pattern',0],['Pico Kart',3,'Race through the track to 1st place!',1],['Brawl Arena',3,'Fight your way to victory!',1]];"

    // full screen on or off
    "let FSARM=0;function isFull(){return !!document.fullscreenElement||(innerHeight>=screen.height-2&&innerWidth>=screen.width-2)}function fsLabel(){$('tb1').textContent=isFull()?'Exit Full Screen':'Full Screen'}function fullScr(){const d=document;if(d.fullscreenElement){d.exitFullscreen();return}if(isFull()){pop('Press F11 to leave full screen.',4000);return}d.documentElement.requestFullscreen().catch(()=>{FSARM=1;pop('The browser only allows full screen after a click or key: click anywhere on this page (or press F11). Opening the console with PicoStation.bat starts it in full screen.',8000)})}function fsArmed(){if(!FSARM)return;FSARM=0;if(!document.fullscreenElement)document.documentElement.requestFullscreen().catch(()=>{})}document.addEventListener('pointerdown',fsArmed,true);document.addEventListener('keydown',fsArmed,true);document.addEventListener('fullscreenchange',fsLabel);addEventListener('resize',fsLabel);"

    // ---- clock sync: the page keeps a copy of the console's clock (largest console-minus-arrival in the last 8 s) ----
    "let SYN=[],CLK=null;"

    // adds a sample from a message stamped with the console's time (µs)
    "function syncAdd(tus){const a=performance.now(),d=tus/1000-a;SYN.push([a,d]);while(SYN.length&&a-SYN[0][0]>8000)SYN.shift();let mx=-1e18;for(const s of SYN)if(s[1]>mx)mx=s[1];CLK=mx}"

    // the console's clock now (ms)
    "function pnow(){return performance.now()+(CLK===null?0:CLK)}"

    // ---- the link: Server-Sent Events from the console at 192.168.22.1 ----
    "let LASTMSG=0,LINK='';"

    // the connection status in the top bar: good while messages keep arriving, poor when they are late, disconnected when they stop
    "function linkShow(now){const a=now-LASTMSG,k=!LASTMSG||a>4000?'off':a>800?'poor':'good';if(k===LINK)return;LINK=k;$('cst').className=k;$('cst').lastChild.textContent='Connection Status: '+(k==='good'?'Good':k==='poor'?'Poor':'Disconnected')}"

    // every message goes here: name and its data
    "function dispatch(n,d){LASTMSG=performance.now();const f=H[n];if(f)f(d)}"

    // a short message at the top of the screen
    "function pop(t,ms){const e=$('pop');e.textContent=t;e.style.display='block';clearTimeout(pop.t);pop.t=setTimeout(()=>e.style.display='none',ms||2500)}"

    // ---- sound: made with Web Audio (no sound files), unlocked by the first click ----
    "let AC=null,MAS=null,NOISE=null,ENG=null;"

    // turns sound on
    "function audioOn(){if(AC)return;try{AC=new (window.AudioContext||window.webkitAudioContext)();MAS=AC.createGain();MAS.gain.value=0.6;MAS.connect(AC.destination);const n=AC.createBuffer(1,AC.sampleRate,AC.sampleRate),c=n.getChannelData(0);for(let i=0;i<c.length;i++)c[i]=Math.random()*2-1;NOISE=n}catch(e){AC=null}}"

    // a click anywhere also turns sound on
    "document.addEventListener('pointerdown',audioOn);"

    // one tone: frequency, delay (s), length, wave, loudness, optional end frequency
    "function tone(f,d,len,type,vol,f2){if(!AC)return;const t=AC.currentTime+d,o=AC.createOscillator(),g=AC.createGain();o.type=type;o.frequency.setValueAtTime(f,t);if(f2)o.frequency.exponentialRampToValueAtTime(f2,t+len);g.gain.setValueAtTime(0.0001,t);g.gain.linearRampToValueAtTime(vol,t+0.008);g.gain.exponentialRampToValueAtTime(0.001,t+len);o.connect(g);g.connect(MAS);o.start(t);o.stop(t+len+0.05)}"

    // a burst of filtered noise (crashes, hits, whooshes)
    "function noise(d,len,freq,type,vol){if(!AC)return;const t=AC.currentTime+d,s=AC.createBufferSource(),f=AC.createBiquadFilter(),g=AC.createGain();s.buffer=NOISE;f.type=type;f.frequency.value=freq;g.gain.setValueAtTime(vol,t);g.gain.exponentialRampToValueAtTime(0.001,t+len);s.connect(f);f.connect(g);g.connect(MAS);s.start(t);s.stop(t+len+0.05)}"

    // the player's engine: a low hum that follows the speed (started once, then retuned every frame)
    "function engine(sp,on){if(!AC)return;if(!ENG){const o=AC.createOscillator(),o2=AC.createOscillator(),g=AC.createGain(),lp=AC.createBiquadFilter();o.type='sawtooth';o2.type='square';lp.type='lowpass';lp.frequency.value=600;g.gain.value=0;o.connect(lp);o2.connect(lp);lp.connect(g);g.connect(MAS);o.start();o2.start();ENG={o,o2,g}}const f=45+Math.abs(sp)*3.2;ENG.o.frequency.setTargetAtTime(f,AC.currentTime,0.05);ENG.o2.frequency.setTargetAtTime(f*0.5,AC.currentTime,0.05);ENG.g.gain.setTargetAtTime(on?0.05:0,AC.currentTime,0.1)}"

    // shows one screen layer and names it in the top bar
    "function scr(id,title){if(SCR!==id){document.querySelectorAll('.scr').forEach(e=>e.classList.toggle('on',e.id==='s_'+id));SCR=id}$('where').textContent=title}"

    // draws a stat bar row
    "function bar(name,v){return `<span>${name}</span><div class='bar'><i style='width:${v*20}%'></i></div>`}"

    // builds the five game tiles on the home screen
    "function buildHome(){$('tiles').innerHTML=GAMES.map((g,i)=>`<div class='tile' id='h${i}'><canvas id='ti${i}' width='560' height='300' style='width:100%'></canvas><h2>${g[0]}</h2><p>${g[2]}</p>${g[3]?`<div class='mp'>Supports Multiplayer</div>`:''}<div class='need'><i id='nd${i}'></i>Use: ${KIND[g[1]]} Controller</div></div>`).join('')}"

    // builds the vehicle cards once (side views drawn on small canvases, player badges underneath)
    "function buildVeh(){$('vehs').innerHTML=VEH.map((v,i)=>`<div class='card' id='v${i}' style='width:200px'><canvas id='vc${i}' width='360' height='190' style='width:100%'></canvas><h2>${v[0]}</h2><div class='st'>${bar('Speed',v[1])+bar('Accel',v[2])+bar('Weight',v[3])+bar('Handling',v[4])+bar('Grip',v[5])+bar('Off-road',v[6])}</div><div class='badges' id='vb${i}'></div></div>`).join('');VEH.forEach((v,i)=>{const c=$('vc'+i).getContext('2d');drawKartSide(c,180,120,1.5,i,'#8a92a6')})}"

    // builds the course cards (track outlines arrive from the console in kp messages)
    "function buildCourses(){$('courses').innerHTML=CRS.map((c,i)=>`<div class='card' id='c${i}' style='width:290px'><canvas id='cc${i}' width='520' height='360' style='width:100%'></canvas><h2>${c[0]}</h2><p>${c[1]} · ${c[3]}${KP[i]?' · '+KP[i].len+' m lap':''}</p></div>`).join('');CRS.forEach((c,i)=>drawCoursePreview(i))}"

    // builds the fighter cards once (portraits on small canvases, player badges underneath)
    "function buildChars(){$('chars').innerHTML=FCH.map((f,i)=>`<div class='card' id='f${i}' style='width:200px'><canvas id='fc${i}' width='300' height='300' style='width:100%;height:150px'></canvas><h2>${f[0]}</h2><p>${f[6]} · ${f[7]}</p><div class='st'>${bar('Speed',f[2])+bar('Power',f[3])+bar('Weight',f[4])+bar('Range',f[5])}</div><div class='badges' id='fb${i}'></div></div>`).join('');FCH.forEach((f,i)=>{const c=$('fc'+i).getContext('2d');c.fillStyle='#0d1018';c.fillRect(0,0,300,300);drawFighter(c,150,250,95,i,'#8a92a6',1,0,0,0,0,performance.now()/1000)})}"

    // builds the stage cards (platform layouts arrive from the console in bp messages)
    "function buildStages(){$('stages').innerHTML=STG.map((s,i)=>`<div class='card' id='t${i}' style='width:300px'><canvas id='tc${i}' width='540' height='320' style='width:100%'></canvas><h2>${s[0]}</h2><p>${s[1]}</p></div>`).join('');STG.forEach((s,i)=>drawStagePreview(i))}"

    // marks the card under the shared cursor
    "function sel(prefix,n){for(let i=0;i<n;i++){const e=$(prefix+i);if(e)e.classList.toggle('sel',i===G.c)}}"

    // each person's badge on the card they are on (solid = ready); the card is marked if anyone is on it
    "function badges(card,badge,n){for(let i=0;i<n;i++){const e=$(badge+i),cd=$(card+i);if(!e)continue;let h='',any=false;for(let p=0;p<G.nh;p++)if(G.pk[p]===i){any=true;h+=`<span class='pb${G.rd[p]?' rd':''}' style='border-color:${PCOL[p]};${G.rd[p]?'background:'+PCOL[p]:'color:'+PCOL[p]}'>P${p+1}${G.rd[p]?' READY':''}</span>`}e.innerHTML=h;cd.classList.toggle('sel',any)}}"

    // a controller's link quality: good while its packets keep coming (at least 4 a second over the last 1.5 s)
    "const PKH=[[],[],[]];function ctlRate(){const t=performance.now();CT.forEach((c,i)=>{const h=PKH[i];if(!c||!c[0]){h.length=0;return}if(h.length&&c[6]<h[h.length-1][1])h.length=0;h.push([t,c[6]]);while(h.length>1&&t-h[0][0]>1500)h.shift()})}function ctlGood(i){const h=PKH[i];if(h.length<2)return true;const dt=(h[h.length-1][0]-h[0][0])/1000;return dt<.5||(h[h.length-1][1]-h[0][1])/dt>=4}"

    // the controller dock: the three controllers with their kind, player, stick and connection status
    "function drawDock(){const on=SCR==='home'||SCR==='check'||SCR==='lobby';$('dock').classList.toggle('on',on);if(!on)return;$('dock').innerHTML=[0,1,2].map(i=>{const c=CT[i];if(!c||!c[0])return `<div class='dc off'><canvas width='44' height='44' style='width:44px'></canvas><div><b>SLOT ${i+1}</b><small>waiting for a controller</small></div></div>`;const g=ctlGood(i);return `<div class='dc'><canvas id='dk${i}' width='44' height='44' style='width:44px'></canvas><div><b>${KIND[c[1]].toUpperCase()} CONTROLLER</b> ${c[2]?`<span class='pt' style='background:${PCOL[c[2]-1]}'>P${c[2]}</span>`:''}<small class='q ${g?'g':'p'}'><i></i>Connection Status: ${g?'Good':'Poor'}</small></div></div>`}).join('');[0,1,2].forEach(i=>{const c=CT[i],e=$('dk'+i);if(!c||!c[0]||!e)return;const x=e.getContext('2d');x.strokeStyle='#444c5e';x.lineWidth=3;x.beginPath();x.arc(22,22,18,0,7);x.stroke();x.fillStyle='#3d8bff';x.beginPath();x.arc(22+c[3]/100*12,22-c[4]/100*12,7,0,7);x.fill()})}"

    // draws a controller on the check screen with the button to press glowing (kind, time)
    "function drawCtl(c,W,H,kind,t){c.clearRect(0,0,W,H);const live=CT.find(q=>q&&q[0]&&q[1]===kind),held=live?live[5]:0,cy=H/2-6;rr(c,16,40,W-32,H-84,26);c.fillStyle='#1b2030';c.fill();c.lineWidth=3;c.strokeStyle='#39404f';c.stroke();c.strokeStyle='#444c5e';c.lineWidth=4;c.beginPath();c.arc(68,cy,34,0,7);c.stroke();c.fillStyle=held&8?'#f2c94c':'#3d8bff';c.beginPath();c.arc(68+(live?live[3]:0)/100*20,cy-(live?live[4]:0)/100*22,15,0,7);c.fill();const B=kind===2?[['','#3d8bff',0],['','#ff4d5e',0],['OK','#ffd23f',4],['','#3ddc84',1],['BACK','#e8ebf2',2]]:kind===1?[['GRIP','#3ddc84',4],['','#e8ebf2',1],['BACK','#2b2f3a',2]]:[['OK','#ff4d5e',4],['','#3d8bff',1],['BACK','#2b2f3a',2]];const slots=B.length+(kind===1?1:0),x0=158,x1=W-56,gap=(x1-x0)/(slots-1),r=kind===2?19:22;B.forEach((b,k)=>{const x=x0+k*gap,y=cy,dn=b[2]&&(held&b[2]);if(b[2]===4){c.strokeStyle='rgba(242,201,76,'+(.35+.35*Math.sin(t*6))+')';c.lineWidth=6;c.beginPath();c.arc(x,y,r+8+2*Math.sin(t*6),0,7);c.stroke()}c.fillStyle=dn?'#ffffff':b[1];c.beginPath();c.arc(x,y,r,0,7);c.fill();if(b[1]==='#2b2f3a'){c.strokeStyle='#8a92a6';c.lineWidth=2;c.stroke()}c.fillStyle=b[1]==='#2b2f3a'&&!dn?'#e8ebf2':'#0b0d12';c.font='700 11px system-ui';c.textAlign='center';c.textBaseline='middle';c.fillText(b[0],x,y);c.textBaseline='alphabetic'});if(kind===1){const x=x0+3*gap;rr(c,x-24,cy-20,48,40,5);c.fillStyle='#1d2230';c.fill();c.strokeStyle='#4a5368';c.lineWidth=2;c.stroke();c.fillStyle='#0b0d12';c.fillRect(x-7,cy-7,14,14);c.fillStyle='#9aa6bd';c.font='700 11px system-ui';c.textAlign='center';c.fillText('IMU',x,cy+36)}c.fillStyle='#8a92a6';c.font='600 13px system-ui';c.textAlign='center';c.fillText(KIND[kind].toUpperCase()+' CONTROLLER'+(live?'':'  (not connected)'),W/2,H-14)}"

    // fills in the check screen's words
    "function checkText(){const need=G.need,live=CT.some(q=>q&&q[0]&&q[1]===need);$('chk_t').textContent=GAMES[G.g][0].toUpperCase();$('chk_h').textContent='Use the '+KIND[need].toUpperCase()+' controller';$('chk_s').textContent=!live?'It is not connected yet. Switch it on: its LED blinks fast while it looks for the console and slowly once connected.':need===1?'Press its green GRIP button. The bowling game runs only on this controller.':need===2?'Press OK (the yellow button). '+GAMES[G.g][0]+' runs only on this controller.':'Press OK. That controller becomes Player 1; up to two more controllers can join next.'}"

    // the lobby seats: who plays, and empty seats waiting for a controller
    "function lobbySeats(){$('lob_t').textContent=GAMES[G.g][0].toUpperCase()+' · PLAYERS';$('seats').innerHTML=[0,1,2].map(p=>{if(p<G.nh){const c=CT[G.pc[p]];return `<div class='seat on' style='border-color:${PCOL[p]}'><b style='color:${PCOL[p]}'>P${p+1}</b><span>${c?KIND[c[1]]+' controller':'controller'}</span><small style='color:var(--mut)'>${p===0?'OK starts':'BACK leaves'}</small></div>`}return `<div class='seat'><b>P${p+1}</b><span>Press OK on another controller</span></div>`}).join('')}"

    // loads the controller's game page into the TV; if it hasn't arrived within 5 s (controller busy), asks again
    "let EXTT=0,EXTOK=1;function extLoad(u){EXTT=performance.now();EXTOK=0;$('extf').onload=()=>{EXTOK=1};$('extf').src=u}setInterval(()=>{const u=$('extf').dataset.u;if(SCR==='ext'&&u&&!EXTOK&&performance.now()-EXTT>5000){$('extf').src='about:blank';setTimeout(()=>extLoad(u),150)}},1000);"

    // shows the screen for the console's mode and screen
    "function showState(){const m=G.m,s=G.s;if(m===0){scr('home','Home');for(let i=0;i<5;i++){const e=$('h'+i);if(e)e.classList.toggle('sel',!G.hr&&i===G.c)}}else if(m===3){scr('check','Controller check · '+GAMES[G.g][0]);checkText()}else if(m===5){scr('lobby','Lobby · '+GAMES[G.g][0]);lobbySeats()}else if(m===4){scr('ext',GAMES[G.g][0]+' · running on the '+KIND[G.need]+' controller');const u='http://'+G.ip+(G.g===1?'/gz':'/');if(G.ip&&$('extf').dataset.u!==u){$('extf').dataset.u=u;extLoad(u)}$('extbar').innerHTML=`PAUSE button on the console for the menu · <a href='${u}' target='_blank'>open directly</a>`}else if(m===1){if(s===0){scr('kveh','Pico Kart · vehicles');badges('v','vb',5)}else if(s===1){scr('kcourse','Pico Kart · course');sel('c',3)}else if(s===2){scr('play','Pico Kart · '+CRS[G.kc][0])}else scr('kres','Pico Kart · results')}else if(m===2){if(s===0){scr('bchar','Brawl Arena · fighters');badges('f','fb',5)}else if(s===1){scr('bstage','Brawl Arena · stage');sel('t',3)}else if(s===2){scr('play','Brawl Arena · '+STG[G.bs][0])}else scr('bres','Brawl Arena · results')}if(m!==4&&$('extf').dataset.u){$('extf').dataset.u='';$('extf').src='about:blank'}$('tb0').classList.toggle('sel',m===0&&G.hr===1&&G.ht===0&&!G.hp);$('tb1').classList.toggle('sel',m===0&&G.hr===1&&G.ht===1&&!G.hp);guideShow();drawDock();pauseShow()}"

    // shows or hides the pause menu: the options, the highlighted one, and a note while a controller game runs
    "function pauseShow(){const on=!!G.pz,cd=on?0:(G.cd||0),w=on||cd?0:(G.wt||0);$('pw').hidden=!w;if(w===1){$('pwt').textContent='Please wait';$('pws').textContent='Hands off the controllers for a moment.'}else if(w===2){$('pwt').textContent='Waiting for the '+KIND[G.need]+' controller to reconnect';$('pws').textContent='Check its battery switch. The console goes home if it is not back in 30 seconds.'}$('cdw').hidden=!cd;if(cd&&$('cdn').textContent!==String(cd)){const e=$('cdn');e.textContent=cd;e.classList.remove('pop');void e.offsetWidth;e.classList.add('pop')}$('pz').hidden=!on;if(!on)return;const back=!!G.pb,pc=G.pw?PCOL[G.pw-1]:'';$('pzp').classList.toggle('drop',!!G.pw&&!back);$('pzp').classList.toggle('back',!!G.pw&&back);if(G.pw){$('pzdt').innerHTML=`<span style='display:inline;font-size:inherit;color:${pc}'>P${G.pw}</span> CONTROLLER ${back?'RECONNECTED':'DISCONNECTED'}`;$('pzds').textContent=back?`P${G.pw}: press OK on Resume to continue (3, 2, 1, go).`:`Check its battery switch. Only P${G.pw}'s controller can Resume, once it is back.`;$('pzi').textContent=back?'✓':'!'}const o=G.pn===3?['Resume',G.m===1?'Quit to kart selection':G.m===4?'Quit to song selection':'Quit to fighter selection','Quit to home']:['Resume','Quit to home'];if(G.pw)o[0]=back?`Resume (P${G.pw} only)`:`Resume (waiting for P${G.pw}'s controller)`;$('pzl').innerHTML=o.map((t,i)=>`<div class='pzo${i===G.ps?' on':''}${i===0&&G.pw&&!back?' dis':''}' style='margin:6px 0'>${t}</div>`).join('');$('pzn').innerHTML=(G.m===4&&G.g===0?'The bowling game on the controller keeps running while this menu is open.<br>':'')+(G.pw?`<span class='k'>STICK</span> up / down · <span class='k'>OK</span> select · only <b>P${G.pw}</b> can resume`:`<span class='k'>STICK</span> up / down · <span class='k'>OK</span> select · <span class='k'>BACK</span> or <span class='k'>PAUSE</span> resume`)}"

    // ---- messages from the console ----
    "const H={};"

    // screen state: mode, screen, cursor, game, players, choices
    "H.st=d=>{const ch=d.m!==G.m||d.s!==G.s;['pc','pk','rd'].forEach(k=>{if(typeof d[k]==='string')d[k]=d[k].split(',').map(Number)});Object.assign(G,d);if(ch&&d.s===2&&d.m===1&&RACE&&RACE.done)RACE=null;if(ch&&d.s===2&&d.m===2&&FIGHT&&FIGHT.done)FIGHT=null;showState()};"

    // the console asks for full screen (OK on the Full Screen button with a controller)
    "H.fs=d=>fullScr();"

    // controller guide: the six pages (title, intro, then each controller's stick and buttons: null = not used in that game)
    "const GPG=[['Home',\"Moving around the console's menus. Every controller works here.\",{0:{y:'PAUSE: in a game, opens the pause pop-up (Resume / Quit to selection / Quit to home) · press again to go back'},3:{st:'Left / right: choose a game · up: top bar buttons',r:'OK: select',k:'BACK',b:''},2:{st:'Left / right: choose a game · up: top bar buttons',y:'OK: select',w:'BACK',b:'',r:'',g:''},1:{st:'Left / right: choose a game · up: top bar buttons',g:'OK: select',k:'BACK',w:''}},'On the home screen, push any thumbstick up to reach the Controller Guide and Full Screen buttons.'],['Pico Bowl','A 10-pin, 10-frame bowling game played with the motion sensor (IMU) controller.',{1:{imu:'Measures your swing: hand speed, aim and wrist twist',g:'GRIP: hold it, swing back, swing forward, let go to bowl · also confirms each calibration pose',st:'',w:'',k:''}},'First time: follow the 3 calibration poses on screen. Twist your wrist as you let go to hook the ball. New game and Recalibrate are in the on-screen Menu (mouse).'],['Guitar Zero','Rhythm game: play each note as it reaches the line. Songs come from real MIDI files.',{2:{st:'Song list: up / down = song, left / right = difficulty · Medium and Hard: push up or down to strum',b:'Fret 1 · any fret starts the song',r:'Fret 2',y:'Fret 3',g:'Fret 4',w:'Fret 5 (Hard only)'}},'Easy: press the fret as the note reaches the line (4 frets). Medium: same notes, hold the fret and strum with the stick. Hard: all 5 frets, more notes and two-fret chords, strum. Results: any fret goes back to the song list. The PAUSE button on the console pauses the song (Resume / Quit to song selection / Quit to home).'],['Color Recall','Memory game: watch the color pattern, then repeat it. Each round adds one more color.',{2:{b:'Repeat the pattern',r:'Repeat the pattern',y:'Repeat the pattern',g:'Repeat the pattern',w:'Repeat the pattern',st:''}},'Any button starts a game (and plays again after game over). You have 5 seconds for each press. The PAUSE button on the console pauses it.'],['Pico Kart','Kart racing for 1-3 players plus computer drivers. The kart speeds up on its own.',{3:{st:'Left / right: steer · down: brake / reverse',r:'ITEM: tap to use · hold to keep it behind you, let go to throw',b:'DRIFT: hold while turning, let go for a mini-turbo',k:'BACK in the menus'},2:{st:'Left / right: steer · down: brake / reverse',y:'ITEM: tap to use · hold, let go to throw',g:'DRIFT: hold while turning, let go for a boost',w:'BACK in the menus',b:'',r:''},1:{st:'Left / right: steer · down: brake / reverse',g:'ITEM: tap to use · hold, let go to throw',w:'DRIFT: hold while turning, let go for a boost',k:'BACK in the menus'}},'Any controller can join in the lobby with OK. Drift longer for a bigger boost: blue sparks after 1 s, orange after 2 s.'],['Brawl Arena','Platform fighting for 1-3 players plus computer fighters, on one shared screen.',{3:{st:'Left / right: move · up: jump (again in the air) · down: drop / fall fast',r:'QUICK ATTACK',b:'HEAVY ATTACK',k:'SHIELD (hold) · BACK in the menus'},2:{st:'Left / right: move · up: jump · down: drop / fall fast',y:'QUICK ATTACK',g:'HEAVY ATTACK',w:'SHIELD (hold) · BACK in the menus',b:'',r:''},1:{st:'Left / right: move · up: jump · down: drop / fall fast',g:'QUICK ATTACK',w:'HEAVY ATTACK',k:'SHIELD (hold) · BACK in the menus'}},'Any controller can join in the lobby with OK. Knock the others off the stage to win.']];"

    // controller guide: button colors and names
    "const GBC={b:['#3d8bff','Blue'],r:['#ff4d5e','Red'],y:['#ffd23f','Yellow'],g:['#3ddc84','Green'],w:['#e8ebf2','White'],k:['#1a1d24','Black']};"

    // controller guide: where each part sits on each breadboard, as built (0 = hub, 1 = bowling, 2 = colors, 3 = stick), and the board names
    "const GLY={0:{bt:[['y',150,60]]},3:{st:[150,60],bt:[['r',214,60],['b',256,60],['k',298,60]]},2:{st:[150,60],bt:[['b',208,60],['r',244,60],['y',280,60],['g',316,60],['w',352,60]]},1:{st:[150,60],bt:[['g',208,60],['w',246,60],['k',284,60]],imu:[360,60]}};const GNM=['Hub (Console)','Bowling Controller','Colors Controller','Stick Controller'];"

    // controller guide: a cartoon of one breadboard (pico, stick, buttons, imu), the parts used on this page bright and glowing, the rest faded
    "function ctlArt(kind,use){const L=GLY[kind],on=k=>use&&use[k],T=(x,y,t)=>`<text x='${x}' y='${y}' fill='#6b6252' font-size='9' font-weight='700' text-anchor='middle' font-family='system-ui'>${t}</text>`;let s=`<svg viewBox='0 0 420 120'><defs><pattern id='ho${kind}' width='7' height='7' patternUnits='userSpaceOnUse'><rect x='2.5' y='2.5' width='2' height='2' fill='#cfc6b2'/></pattern></defs><rect x='3' y='6' width='414' height='108' rx='6' fill='#efe9dc' stroke='#d6cdb8' stroke-width='2'/><rect x='10' y='12' width='400' height='8' fill='url(#ho${kind})'/><rect x='10' y='100' width='400' height='8' fill='url(#ho${kind})'/><line x1='10' y1='22' x2='410' y2='22' stroke='#e0505a' stroke-width='1.5'/><line x1='10' y1='98' x2='410' y2='98' stroke='#4a78d0' stroke-width='1.5'/><rect x='10' y='28' width='400' height='64' fill='url(#ho${kind})'/><rect x='10' y='58' width='400' height='4' fill='#e2dac8'/><rect x='6' y='52' width='12' height='16' rx='2' fill='#b9bec8' stroke='#8b919c'/><rect x='16' y='38' width='94' height='44' rx='3' fill='#1f7a40' stroke='#145c2f' stroke-width='1.5'/><rect x='44' y='52' width='16' height='16' fill='#20242c'/><rect x='80' y='44' width='24' height='26' rx='2' fill='#c9ced6' stroke='#9aa0aa'/><text x='62' y='80' fill='#bfe6c9' font-size='7' font-weight='700' text-anchor='middle' font-family='system-ui'>PICO 2 W</text>`;if(L.st){const a=L.st,o=on('st')?1:.3;s+=`<g opacity='${o}'>${on('st')?`<rect x='${a[0]-33}' y='${a[1]-33}' width='66' height='66' rx='10' fill='none' stroke='#3d8bff' stroke-width='3' opacity='.6'/>`:''}<rect x='${a[0]-28}' y='${a[1]-28}' width='56' height='56' rx='6' fill='#1f3f9e' stroke='#16307a' stroke-width='2'/><circle cx='${a[0]}' cy='${a[1]}' r='19' fill='#2a2d33'/><circle cx='${a[0]}' cy='${a[1]}' r='13' fill='#15171b'/><circle cx='${a[0]-4}' cy='${a[1]-5}' r='4' fill='#3a3e46'/></g>`}if(L.imu){const m=L.imu,o=on('imu')?1:.3;s+=`<g opacity='${o}'>${on('imu')?`<rect x='${m[0]-27}' y='${m[1]-25}' width='54' height='50' rx='7' fill='none' stroke='#3d8bff' stroke-width='3' opacity='.6'/>`:''}<rect x='${m[0]-22}' y='${m[1]-20}' width='44' height='40' rx='4' fill='#1d2230' stroke='#0d1018' stroke-width='1.5'/><rect x='${m[0]-7}' y='${m[1]-7}' width='14' height='14' fill='#0b0d12'/>${[-15,-5,5,15].map(d=>`<circle cx='${m[0]+d}' cy='${m[1]+15}' r='2' fill='#d4b048'/>`).join('')}</g>`+T(m[0],m[1]-28,'IMU')}L.bt.forEach(b=>{const c=GBC[b[0]][0],u=on(b[0]),o=u?1:.25;s+=`<g opacity='${o}'>${u?`<circle cx='${b[1]}' cy='${b[2]}' r='19' fill='${c}' opacity='.3'/>`:''}<rect x='${b[1]-13}' y='${b[2]-13}' width='26' height='26' rx='3' fill='#24272e'/><circle cx='${b[1]}' cy='${b[2]}' r='11.5' fill='${c}' stroke='${b[0]==='k'?'#555b66':'rgba(0,0,0,.3)'}' stroke-width='2'/><circle cx='${b[1]-3.5}' cy='${b[2]-4}' r='3.5' fill='#fff' opacity='.3'/></g>`});return s+'</svg>'}"

    // controller guide: one controller's row (its breadboard drawing, then what each part does)
    "function guideCard(kind,use){const name=GNM[kind].toUpperCase();if(!use)return `<div class='gc no'><div class='art'>${ctlArt(kind,null)}</div><div class='txt'><h3>${name}</h3><ul><li class='off'>Not used in this game</li></ul></div></div>`;const L=GLY[kind],rows=[];if(L.st)rows.push([`<i style='background:#2a2d33'></i>`,'Stick',use.st]);L.bt.forEach(b=>rows.push([`<i style='background:${GBC[b[0]][0]}'></i>`,GBC[b[0]][1],use[b[0]]]));if(L.imu&&use.imu!==undefined)rows.push([`<i style='background:#1d2230;border-radius:3px'></i>`,'IMU',use.imu]);return `<div class='gc'><div class='art'>${ctlArt(kind,use)}</div><div class='txt'><h3>${name}</h3><ul>${rows.map(r=>r[2]?`<li>${r[0]}<span><b>${r[1]}</b>: ${r[2]}</span></li>`:`<li class='off'>${r[0]}<span>${r[1]}: not used</span></li>`).join('')}</ul></div></div>`}"

    // controller guide: the page open (the mouse's choice right after a click, then the console's)
    "let GLOC=0,GLT=-1e9,GSHOWN=-1;function guidePage(){return G.m===0&&performance.now()-GLT>1500?(G.hp||0):GLOC}"

    // controller guide: shows the open page (or hides the pop-up)
    "function guideShow(){const p=guidePage();if(p===GSHOWN)return;GSHOWN=p;$('gd').hidden=!p;if(!p)return;const P=GPG[p-1];$('gdt').innerHTML=GPG.map((q,i)=>`<button class='${i===p-1?'on':''}' onclick='guideSet(${i+1})'>${q[0]}</button>`).join('');$('gdx').innerHTML=`<p class='gdi'>${P[1]}</p><div class='gdb'>${(p===1?[0,3,2,1]:[3,2,1]).map(k=>guideCard(k,P[2][k])).join('')}</div><p class='gdn'>${P[3]}</p>`}"

    // controller guide: the mouse opens, turns or closes it (the console hears about it too, so the controllers stay in step)
    "function guideSet(n){GLOC=n;GLT=performance.now();guideShow();setTimeout(guideShow,1600);if(location.protocol==='http:')fetch('/ui?h='+n,{cache:'no-store'}).catch(()=>{})}"

    // the logo (drawn here once, shown in the top bar and on the home screen)
    "const LOGO=`<svg viewBox='18 30 988 968' aria-label='PicoStation'><defs><linearGradient id='lgb' x1='0' y1='0' x2='0' y2='1'><stop offset='0' stop-color='#2a3142'/><stop offset='1' stop-color='#171b26'/></linearGradient></defs><path d='M509 250V540' stroke='#d3d8e3' stroke-width='34' stroke-linecap='round'/><circle cx='509' cy='152' r='118' fill='#c51b4b' stroke='#000' stroke-width='14'/><path d='M138 540H880L988 982H34Z' fill='url(#lgb)' stroke='#000' stroke-width='30' stroke-linejoin='round'/><text x='512' y='722' font-family='system-ui,Segoe UI,Roboto,sans-serif' font-size='178' font-weight='700' fill='#3ddc84' text-anchor='middle'>Pico</text><text x='512' y='912' font-family='system-ui,Segoe UI,Roboto,sans-serif' font-size='178' font-weight='700' fill='#3ddc84' text-anchor='middle'>Station</text></svg>`;"

    // the three controllers (10 times a second on menu screens): on, kind, player, stick, buttons, packets, address
    "H.cs=d=>{syncAdd(d.t);CT=d.c.split(';').map(s=>{const a=s.split(',');return a.slice(0,7).map(Number).concat([a[7]])});ctlRate();drawDock();GAMES.forEach((g,i)=>{const e=$('nd'+i);if(e)e.classList.toggle('ok',CT.some(q=>q&&q[0]&&q[1]===g[1]))});if(SCR==='check')checkText();if(SCR==='lobby')lobbySeats()};"

    // the wrong controller answered the check
    "H.cw=d=>{pop('That is the '+KIND[d.t]+' controller. This game needs the '+KIND[G.need]+' controller.');tone(220,0,.18,'square',.12)};"

    // a course outline for the course select screen
    "H.kp=d=>{KP[d.c]={len:d.len,pts:d.q.split(';').map(s=>s.split(',').map(Number))};buildCourses();sel('c',3)};"

    // a stage layout for the stage select screen
    "H.bp=d=>{BP[d.s]=d.pl.split(';').map(s=>s.split(',').map(Number));drawStagePreview(d.s)};"

    // the pictures on the five home tiles
    "function drawTileArt(){let c=$('ti0').getContext('2d'),g=c.createLinearGradient(0,0,0,300);g.addColorStop(0,'#2a1d14');g.addColorStop(1,'#120c08');c.fillStyle=g;c.fillRect(0,0,560,300);c.fillStyle='#c99a62';c.beginPath();c.moveTo(250,40);c.lineTo(310,40);c.lineTo(470,300);c.lineTo(90,300);c.closePath();c.fill();c.strokeStyle='rgba(90,60,30,.5)';c.lineWidth=2;for(let k=1;k<6;k++){c.beginPath();c.moveTo(250+k*10,40);c.lineTo(90+k*63,300);c.stroke()}[4,3,2,1].forEach((n,r)=>{for(let j=0;j<n;j++){const x=280+(j-(n-1)/2)*13,y=60+r*7,w=8+r*.6,h=17+r;c.fillStyle='rgba(0,0,0,.25)';c.beginPath();c.ellipse(x,y+1,w*.6,2,0,0,7);c.fill();c.fillStyle='#f4f1e6';rr(c,x-w/2,y-h,w,h,w/2);c.fill();c.fillStyle='#e2343f';c.fillRect(x-w/2,y-h*.72,w,2.5)}});c.fillStyle='#3d8bff';c.beginPath();c.arc(285,230,30,0,7);c.fill();c.fillStyle='#1b2a55';[[275,220],[292,218],[284,236]].forEach(p=>{c.beginPath();c.arc(p[0],p[1],4,0,7);c.fill()});c=$('ti1').getContext('2d');c.fillStyle='#0d1018';c.fillRect(0,0,560,300);const LC=['#3d8bff','#ff4d5e','#ffd23f','#3ddc84','#e8ebf2'];LC.forEach((col,k)=>{const x=80+k*100;c.fillStyle='rgba(255,255,255,.05)';c.fillRect(x-40,0,80,300);c.fillStyle=col;[40,140,90].forEach((y,j)=>{if((k+j)%2){c.beginPath();c.ellipse(x,y+k*14,30,12,0,0,7);c.fill()}});c.strokeStyle=col;c.lineWidth=4;c.beginPath();c.arc(x,255,26,0,7);c.stroke()});c=$('ti2').getContext('2d');c.fillStyle='#0d1018';c.fillRect(0,0,560,300);['#3d8bff','#ff4d5e','#ffd23f','#3ddc84','#e8ebf2'].forEach((col,k)=>{const x=70+k*105,lit=k===1||k===3;c.globalAlpha=lit?1:.35;c.fillStyle=col;c.beginPath();c.arc(x,130,42,0,7);c.fill();if(lit){c.globalAlpha=.25;c.beginPath();c.arc(x,130,62,0,7);c.fill()}c.globalAlpha=1});['#ff4d5e','#3ddc84','#3d8bff','#ff4d5e'].forEach((col,k)=>{c.fillStyle=col;c.fillRect(170+k*60,230,44,14)});c=$('ti3').getContext('2d');g=c.createLinearGradient(0,0,0,300);g.addColorStop(0,'#4f93dc');g.addColorStop(.5,'#cfe6f6');g.addColorStop(.5,'#4c9a3a');g.addColorStop(1,'#3f8a30');c.fillStyle=g;c.fillRect(0,0,560,300);c.fillStyle='#5d6069';c.beginPath();c.moveTo(258,150);c.lineTo(302,150);c.lineTo(560,300);c.lineTo(0,300);c.closePath();c.fill();drawKartSide(c,190,262,2.1,0,'#3d8bff');drawKartSide(c,390,250,1.6,1,'#ff4d5e');drawKartSide(c,300,190,.8,2,'#3ddc84');c=$('ti4').getContext('2d');g=c.createLinearGradient(0,0,0,300);g.addColorStop(0,'#1d2a5c');g.addColorStop(1,'#7d6fb8');c.fillStyle=g;c.fillRect(0,0,560,300);c.fillStyle='#47527a';c.fillRect(50,235,460,65);c.fillStyle='#aab6da';c.fillRect(50,235,460,12);drawFighter(c,170,235,58,0,'#3d8bff',1,3,1,.33,0,0,0,0);drawFighter(c,300,235,58,4,'#3ddc84',1,0,0,0,0,0,0,0);drawFighter(c,410,235,58,2,'#ff4d5e',-1,3,0,.1,0,0,0,0)}"

    // ---- small helpers: mix, angle mix, limit, rounded box ----
    "function lerp(a,b,t){return a+(b-a)*t}function alerp(a,b,t){let d=b-a;while(d>Math.PI)d-=2*Math.PI;while(d<-Math.PI)d+=2*Math.PI;return a+d*t}function clamp(v,a,b){return v<a?a:v>b?b:v}function rr(c,x,y,w,h,r){c.beginPath();c.moveTo(x+r,y);c.arcTo(x+w,y,x+w,y+h,r);c.arcTo(x+w,y+h,x,y+h,r);c.arcTo(x,y+h,x,y,r);c.arcTo(x,y,x+w,y,r);c.closePath()}"

    // a color made lighter (k above 0) or darker (k below 0)
    "function shade(h,k){const n=parseInt(h.slice(1),16);let r=n>>16,g=n>>8&255,b=n&255;if(k>0){r+=(255-r)*k;g+=(255-g)*k;b+=(255-b)*k}else{r*=1+k;g*=1+k;b*=1+k}return 'rgb('+(r|0)+','+(g|0)+','+(b|0)+')'}"

    // a repeatable random number maker (the same scenery every time)
    "function srand(s){return function(){s=(s*1664525+1013904223)>>>0;return s/4294967296}}"

    // a time in ms as m:ss.cc
    "function fmtT(ms){if(ms<0)ms=0;const m=Math.floor(ms/60000),s=Math.floor(ms/1000)%60,cs=Math.floor(ms/10)%100;return m+':'+(s<10?'0':'')+s+'.'+(cs<10?'0':'')+cs}"

    // text with a dark outline (readable on any background)
    "function otext(c,t,x,y,fill,lw){c.lineJoin='round';c.lineWidth=lw;c.strokeStyle='rgba(0,0,0,.75)';c.strokeText(t,x,y);c.fillStyle=fill;c.fillText(t,x,y)}"

    // colors for 1st to 4th place
    "const PLC=['#ffd23f','#d6dde8','#e09a5a','#ff6b6b'];"

    // vehicle shapes (m): length, width, body height, wheel radius, wheel width
    "const VD=[[2.2,1.4,.5,.3,.32],[2.6,1.3,.36,.27,.34],[2.1,1.6,.55,.44,.42],[2.6,1.6,.8,.36,.38],[1.8,1.0,.45,.24,.22]];"

    // course looks: sky, ground, off-road, road, kerbs, tyre wall, far hills, scenery
    "const THEME=[{sky:['#4f93dc','#cfe6f6'],g:'#4c9a3a',off:['#8f7a4e','#86724a'],road:['#5d6069','#575a63'],kerb:['#d8343a','#f2f2f2'],wall:'#2c3a2a',far:['#3f7a46','#5d9a5a'],dust:'#a08a5a'},{sky:['#6a84ad','#e3ecf5'],g:'#e6edf5',off:['#c3d0df','#bccadb'],road:['#9cc4de','#94bdd8'],kerb:['#2f63b0','#ffffff'],wall:'#56657c',far:['#9fb0c8','#cdd8e6'],dust:'#ffffff'},{sky:['#e08a46','#f7dca4'],g:'#dcb36d',off:['#c29150','#b98a4b'],road:['#6e625a','#685c55'],kerb:['#b23c28','#f3e3c3'],wall:'#6e4528',far:['#b0703e','#cf9a5e'],dust:'#d9b070'}];"

    // a vehicle seen from the side (vehicle cards): ground point, size, vehicle, color
    "function drawKartSide(c,x,y,s,v,col){const u=s*34,d=VD[v],L=d[0]*u,Hb=d[2]*u,wr=d[3]*u,by=-wr*1.05,dk=shade(col,-.5);c.save();c.translate(x,y);c.fillStyle='rgba(0,0,0,.35)';c.beginPath();c.ellipse(0,0,L*.6,5*s,0,0,7);c.fill();c.fillStyle=col;c.strokeStyle=dk;c.lineWidth=2*s;c.lineJoin='round';if(v===1){c.beginPath();c.moveTo(-L/2,by);c.lineTo(L/2,by);c.lineTo(L*.32,by-Hb*.8);c.lineTo(-L*.1,by-Hb*1.15);c.lineTo(-L/2,by-Hb*1.2);c.closePath();c.fill();c.stroke();c.fillStyle=dk;c.fillRect(-L/2-3*s,by-Hb*2.4,L*.2,5*s);c.fillRect(-L/2+3*s,by-Hb*2.3,4*s,Hb*1.2)}else if(v===3){rr(c,-L/2,by-Hb,L,Hb,6*s);c.fill();c.stroke();c.fillStyle=shade(col,-.25);rr(c,-L/2,by-Hb*1.9,L*.42,Hb*.95,5*s);c.fill();c.stroke()}else if(v===4){rr(c,-L/2,by-Hb*.7,L,Hb*.7,5*s);c.fill();c.stroke();c.strokeStyle='#cfd5e0';c.lineWidth=4*s;c.beginPath();c.moveTo(L*.36,by);c.lineTo(L*.3,by-Hb*2.7);c.lineTo(L*.16,by-Hb*2.8);c.stroke()}else{rr(c,-L/2,by-Hb,L,Hb,8*s);c.fill();c.stroke();if(v===2){c.strokeStyle='#d8dde6';c.lineWidth=3*s;c.beginPath();c.moveTo(-L*.38,by-Hb);c.lineTo(-L*.28,by-Hb*2.7);c.lineTo(L*.08,by-Hb*2.7);c.lineTo(L*.18,by-Hb);c.stroke()}}const hx=v===4?-L*.05:-L*.12,hy=by-Hb-(v===1?.3:.42)*u;c.fillStyle='#2a2f3a';rr(c,hx-.24*u,hy,.48*u,.5*u,4*s);c.fill();c.fillStyle=col;c.beginPath();c.arc(hx,hy-.06*u,.3*u,0,7);c.fill();c.strokeStyle=dk;c.lineWidth=2*s;c.stroke();c.fillStyle='#1b2030';c.beginPath();c.arc(hx+.1*u,hy-.08*u,.17*u,-.9,.9);c.fill();for(const wx of[-L*.33,L*.33]){c.fillStyle='#1a1c22';c.beginPath();c.arc(wx,-wr,wr,0,7);c.fill();c.fillStyle='#8a92a6';c.beginPath();c.arc(wx,-wr,wr*.42,0,7);c.fill()}c.restore()}"

    // an item icon: 1 banana, 2 green shell, 3 red shell, 4 mushroom (center, size)
    "function drawItem(c,x,y,sz,t){c.save();c.translate(x,y);const r=sz/2;c.lineWidth=Math.max(1,sz*.05);if(t===1){c.fillStyle='#ffd83a';c.strokeStyle='#8a6a10';c.beginPath();c.arc(-r*.25,-r*.25,r*.85,.15,1.95);c.arc(-r*.55,-r*.6,r*.95,1.75,.35,true);c.closePath();c.fill();c.stroke();c.fillStyle='#5a3a10';c.fillRect(r*.45,-r*.35,r*.22,r*.22)}else if(t===2||t===3){const g=t===2?'#2fbf56':'#e2343f';c.fillStyle='#f4f1e6';c.beginPath();c.ellipse(0,r*.25,r*.85,r*.45,0,0,7);c.fill();c.fillStyle=g;c.strokeStyle=shade(g,-.5);c.beginPath();c.arc(0,r*.15,r*.78,Math.PI,0);c.closePath();c.fill();c.stroke();c.fillStyle='rgba(255,255,255,.75)';for(const dx of[-.42,0,.42]){c.beginPath();c.arc(dx*r,-r*.15,r*.16,0,7);c.fill()}}else if(t===4){c.fillStyle='#f3e2bf';rr(c,-r*.38,-r*.05,r*.76,r*.8,r*.2);c.fill();c.fillStyle='#e2343f';c.strokeStyle='#7a1018';c.beginPath();c.arc(0,0,r*.9,Math.PI,0);c.closePath();c.fill();c.stroke();c.fillStyle='#fff';for(const p of[[-.45,-.35],[.4,-.4],[0,-.7]]){c.beginPath();c.arc(p[0]*r,p[1]*r,r*.17,0,7);c.fill()}}c.restore()}"

    // a course outline on its card (outline points arrive from the Pico)
    "function drawCoursePreview(i){const cv=$('cc'+i);if(!cv)return;const c=cv.getContext('2d'),T=THEME[CRS[i][2]],g=c.createLinearGradient(0,0,0,360);g.addColorStop(0,T.g);g.addColorStop(1,shade(T.g,-.18));c.fillStyle=g;c.fillRect(0,0,520,360);const k=KP[i];if(!k){c.fillStyle='rgba(0,0,0,.45)';c.font='600 22px system-ui';c.textAlign='center';c.fillText('loading',260,185);return}let a=1e9,b=-1e9,e=1e9,f=-1e9;for(const p of k.pts){a=Math.min(a,p[0]);b=Math.max(b,p[0]);e=Math.min(e,p[1]);f=Math.max(f,p[1])}const sc=Math.min(450/(b-a),290/(f-e)),ox=260-(a+b)/2*sc,oy=180+(e+f)/2*sc;c.lineJoin='round';c.beginPath();k.pts.forEach((p,j)=>{const x=ox+p[0]*sc,y=oy-p[1]*sc;j?c.lineTo(x,y):c.moveTo(x,y)});c.closePath();c.strokeStyle='rgba(0,0,0,.3)';c.lineWidth=22;c.stroke();c.strokeStyle=T.kerb[0];c.lineWidth=17;c.stroke();c.strokeStyle=T.road[0];c.lineWidth=12;c.stroke();const p=k.pts[0];c.fillStyle='#fff';c.strokeStyle='#111';c.lineWidth=3;c.beginPath();c.arc(ox+p[0]*sc,oy-p[1]*sc,8,0,7);c.fill();c.stroke()}"

    // ---- Pico Kart: race data from the Pico ----
    "let KFX=[];"

    // a new race: course, look, size, laps, item boxes, racers (the center line follows in kt pieces)
    "H.kt0=d=>{RACE={c:d.c,hum:d.hum||1,cams:[],th:d.th,n:d.n,w:d.w/10,laps:d.laps,bx:d.bx.split(';').map(s=>s.split(',').map(v=>v/10)),v:d.v.split(',').map(Number),col:d.col.split(','),nm:d.nm.split(','),px:new Float32Array(d.n),py:new Float32Array(d.n),got:0,ready:false,fr:[],dtE:16.7,beep:[9,9,9],done:false,toast:[],fovk:[0,0,0]};KFX=[]};"

    // a piece of the center line (decimeters)
    "H.kt=d=>{const R=RACE;if(!R)return;const q=d.q.split(';');q.forEach((s,j)=>{const a=s.split(','),i=d.i+j;if(i<R.n){R.px[i]=a[0]/10;R.py[i]=a[1]/10}});R.got=Math.max(R.got,d.i+q.length);if(R.got>=R.n&&!R.ready)trackPrep(R)};"

    // the whole center line arrived: road edges, map size and scenery
    "function trackPrep(R){const n=R.n;R.nx=new Float32Array(n);R.ny=new Float32Array(n);for(let i=0;i<n;i++){const a=(i+n-1)%n,b=(i+1)%n,dx=R.px[b]-R.px[a],dy=R.py[b]-R.py[a],l=Math.hypot(dx,dy)||1;R.nx[i]=-dy/l;R.ny[i]=dx/l}let a=1e9,b=-1e9,e=1e9,f=-1e9;for(let i=0;i<n;i++){a=Math.min(a,R.px[i]);b=Math.max(b,R.px[i]);e=Math.min(e,R.py[i]);f=Math.max(f,R.py[i])}R.bb=[a,b,e,f];const rnd=srand(R.c*977+13),hw=R.w/2,sc=[];for(let i=0;i<n;i+=3)for(const sd of[-1,1]){if(rnd()<.4)continue;const o=hw+8+rnd()*28,x=R.px[i]+R.nx[i]*o*sd,y=R.py[i]+R.ny[i]*o*sd;let ok=true;for(let j=0;j<n;j+=2){const dx=R.px[j]-x,dy=R.py[j]-y;if(dx*dx+dy*dy<(hw+8)*(hw+8)){ok=false;break}}if(ok)sc.push([x,y,R.th*2+(rnd()<.7?0:1),.8+rnd()*.5])}R.sc=sc;R.ready=true}"

    // one race frame: karts, items on the track, item boxes (kept for smooth in-between drawing)
    "H.kf=d=>{syncAdd(d.t);const R=RACE;if(!R)return;const f={t:d.t/1000,rt:d.rt,k:d.k.split(';').map(s=>s.split(',').map(Number)),o:d.o?d.o.split(';').map(s=>s.split(',').map(Number)):[],bx:d.bx};const L=R.fr[R.fr.length-1];if(L){if(f.t<=L.t)return;R.dtE=R.dtE*.9+Math.min(f.t-L.t,100)*.1}R.fr.push(f);if(R.fr.length>40)R.fr.shift()};"

    // the race as it was a moment ago, mixed between the two frames around that time
    "function raceSample(R){const fr=R.fr;if(!fr.length)return null;const tt=pnow()-clamp(R.dtE*2.5,30,160);let a=fr[0],b=fr[0];for(let i=fr.length-1;i>=0;i--){if(fr[i].t<=tt){a=fr[i];b=fr[i+1]||fr[i];break}}const al=b.t>a.t?clamp((tt-a.t)/(b.t-a.t),0,1):0;const k=b.k.map((q,i)=>{const p=a.k[i]||q;return{x:lerp(p[0],q[0],al)/100,y:lerp(p[1],q[1],al)/100,hd:alerp(p[2]/1000,q[2]/1000,al),fwd:lerp(p[3],q[3],al)/100,fl:q[4],item:q[5],lap:q[6],place:q[7],ch:q[8]/100,spin:q[9]}});const same=a.o.length===b.o.length&&a.o.every((o,i)=>o[0]===b.o[i][0]);const o=b.o.map((q,i)=>same?[q[0],lerp(a.o[i][1],q[1],al)/10,lerp(a.o[i][2],q[2],al)/10]:[q[0],q[1]/10,q[2]/10]);return{rt:lerp(a.rt,b.rt,al),k,o,bx:b.bx}}"

    // a shower of particles at a spot (x, y, height): how many, colors, speed, falls?, size, life
    "function kburst(x,y,h,n,cols,sp,gr,sz,life){for(let i=0;i<n;i++){const a=Math.random()*7,v=sp*(.4+Math.random()*.6);KFX.push({x,y,h,vx:Math.cos(a)*v,vy:Math.sin(a)*v,vh:gr?sp*(.5+Math.random()):(Math.random()-.5)*sp,g:gr,t:0,life:life*(.6+Math.random()*.6),col:cols[i%cols.length],sz})}}"

    // a big message in one person's view (p = their kart)
    "function ktoast(t,col,p){if(RACE)RACE.toast.push({t,col,p,t0:performance.now()})}"

    // race events: sounds, sparkles and messages
    "H.ke=d=>{const R=RACE;if(!R)return;const L=R.fr[R.fr.length-1],kk=(L&&d.k!==undefined)?L.k[d.k]:null,x=kk?kk[0]/100:0,y=kk?kk[1]/100:0,me=d.k!==undefined&&d.k<R.hum;if(d.e===1){const b=R.bx[d.b];if(b)kburst(b[0],b[1],1,18,['#ff4d5e','#ffd23f','#3ddc84','#3d8bff','#c86bff'],5,1,.12,.7);if(me){tone(880,0,.07,'square',.12);tone(1320,.06,.1,'square',.1)}}else if(d.e===2){if(me){tone(660,0,.08,'triangle',.25);tone(990,.07,.14,'triangle',.25)}}else if(d.e===3){if(kk&&(me||Math.hypot(x-CX,y-CY)<60))noise(0,.25,1400,'bandpass',me?.5:.25)}else if(d.e===4){kburst(x,y,1,22,['#ffd23f','#ffffff','#ff8a3d'],7,1,.16,.8);if(me||Math.hypot(x-CX,y-CY)<60){noise(0,.4,700,'lowpass',me?.9:.4);tone(320,0,.4,'sawtooth',me?.2:.08,70)}}else if(d.e===5){if(kk)kburst(x,y,.4,10,d.l===2?['#ff8a3d','#ffd23f']:d.l===3?['#ff4d5e','#ffffff']:['#5ab4ff','#ffffff'],4,0,.14,.4);if(me)tone(200,0,.4,'sawtooth',.14,900)}else if(d.e===6){if(me){ktoast(d.lap===R.laps?'FINAL LAP':'LAP '+d.lap,'#ffffff',d.k);tone(660,0,.12,'triangle',.3);tone(880,.12,.12,'triangle',.3);tone(1320,.24,.3,'triangle',.3)}}else if(d.e===7){if(me){ktoast('FINISH!','#ffd23f',d.k);[523,659,784,1047].forEach((f,i)=>tone(f,i*.13,i===3?.6:.15,'square',.12))}}else if(d.e===8){kburst(d.x/10,d.y/10,1,12,['#ffffff','#9ad0ff'],5,1,.12,.5);tone(1300,0,.06,'square',.1)}else if(d.e===9){if(me)noise(0,.15,400,'lowpass',.5)}else if(d.e===10){tone(1046,0,.6,'square',.16)}};"

    // the race results table
    "H.kx=d=>{const R=RACE,nm=R?R.nm:['P1','Blaze','Fern','Sunny'],vv=R?R.v:[0,1,2,3],hum=R?R.hum:1;if(R)R.done=true;const rows=d.r.split(';').map(s=>s.split(',').map(Number));const best=rows.findIndex(r=>r[0]<hum);$('kres_t').textContent=best===0?nm[rows[0][0]]+' WINS!':best>=0?'BEST PLAYER: '+nm[rows[best][0]]+' · '+PLACE[best].toUpperCase():'RESULTS';$('kres').innerHTML='<tr><th>Place</th><th>Racer</th><th>Vehicle</th><th>Time</th></tr>'+rows.map((r,i)=>`<tr class='${r[0]<hum?'me':''}'><td style='color:${PLC[i]};font-weight:800'>${PLACE[i]}</td><td><span class='cdot' style='background:${PCOL[r[0]]}'></span>${nm[r[0]]}${r[0]>=hum?' (computer)':''}</td><td>${VEH[vv[r[0]]][0]}</td><td>${r[1]<0?'did not finish':fmtT(r[1])}</td></tr>`).join('')};"

    // ---- Pico Kart: the 3D camera (behind the player's kart) ----
    "let CX=0,CY=0,CF0=1,CF1=0,CHt=2.5,FOC=600,W2=0,HZ=0,VIEW=0;const NEAR=.5;"

    // a world point in camera space: [to the right, ahead]
    "function toCam(X,Y){const dx=X-CX,dy=Y-CY;return[dx*CF1-dy*CF0,dx*CF0+dy*CF1]}"

    // a camera-space point [right, ahead, height] on the screen
    "function proj(q){const s=FOC/q[1];return[W2+q[0]*s,HZ+(CHt-q[2])*s]}"

    // fills a flat or upright shape given in camera space, cut off just in front of the camera
    "function poly3(c,P,col){const Q=[];for(let i=0;i<P.length;i++){const A=P[i],B=P[(i+1)%P.length],ia=A[1]>=NEAR,ib=B[1]>=NEAR;if(ia)Q.push(A);if(ia!==ib){const t=(NEAR-A[1])/(B[1]-A[1]);Q.push([A[0]+(B[0]-A[0])*t,NEAR,A[2]+(B[2]-A[2])*t])}}if(Q.length<3)return;c.beginPath();for(let i=0;i<Q.length;i++){const p=proj(Q[i]);i?c.lineTo(p[0],p[1]):c.moveTo(p[0],p[1])}c.closePath();c.fillStyle=col;c.fill()}"

    // the pieces of each vehicle as boxes: front-back, right-left, bottom-top (m), and a color key (0 body, 1 dark, 2 tyre, 3 metal, 4 seat, 5 body dark)
    "function kartParts(v){const d=VD[v],L=d[0],W=d[1],H=d[2],r=d[3],w=d[4],b=r*.85,P=[];for(const su of[-1,1])for(const sv of[-1,1]){const v0=sv>0?W/2-w:-W/2;P.push([su*L*.33-r,su*L*.33+r,v0,v0+w,0,2*r,2])}const bw=W/2-w*.85;if(v===1){P.push([-L/2,L*.5,-bw,bw,b,b+H,0]);P.push([L*.15,L*.5,-bw*.7,bw*.7,b+H,b+H+.08,5]);P.push([-L/2,-L/2+.3,-W/2,W/2,b+H+.42,b+H+.52,1]);P.push([-L/2+.08,-L/2+.18,-.05,.05,b+H,b+H+.42,1])}else if(v===3){P.push([-L/2,L/2,-bw,bw,b,b+H,0]);P.push([-L/2,-L*.08,-bw,bw,b+H,b+H+.55,5])}else if(v===4){P.push([-L/2,L/2,-bw,bw,b,b+H*.7,0]);P.push([L*.28,L*.36,-.06,.06,b,b+H+.75,3]);P.push([L*.26,L*.34,-.42,.42,b+H+.68,b+H+.76,1])}else{P.push([-L/2,L/2,-bw,bw,b,b+H,0]);if(v===2){P.push([-L*.3,-L*.24,-bw,-bw+.08,b+H,b+H+.95,3]);P.push([-L*.3,-L*.24,bw-.08,bw,b+H,b+H+.95,3]);P.push([-L*.3,-L*.24,-bw,bw,b+H+.87,b+H+.95,3])}}if(v!==4)P.push([-L*.32,-L*.02,-.3,.3,b+H,b+H+.32,4]);P.push([-L*.26,-L*.04,-.24,.24,b+H,b+H+.62,5]);return P}"

    // draws one kart from boxes (only the faces turned to the camera), then its effects
    "function drawKart3D(c,K,i,R){const v=R.v[i],d=VD[v],L=d[0],Wd=d[1],Hb=d[2],b=d[3]*.85,col=R.col[i],f0=Math.cos(K.hd),f1=Math.sin(K.hd),now=performance.now()/1000;const P=(u,w,h)=>{const X=K.x+f0*u-f1*w,Y=K.y+f1*u+f0*w,p=toCam(X,Y);return[p[0],p[1],h,X,Y]};poly3(c,[P(-L*.6,-Wd*.62,.02),P(L*.6,-Wd*.62,.02),P(L*.6,Wd*.62,.02),P(-L*.6,Wd*.62,.02)],'rgba(0,0,0,.32)');const CK=[col,'#23272f','#15171c','#c9d0db','#2b303b',shade(col,-.3)];const parts=kartParts(v).map(q=>{const m=P((q[0]+q[1])/2,(q[2]+q[3])/2,0);return[m[1],q]});const hd=P(-L*.15,0,b+Hb+.95);parts.push([hd[1]-.01,null]);parts.sort((a,b)=>b[0]-a[0]);for(const pp of parts){const q=pp[1];if(!q){if(hd[1]<NEAR)continue;const s=hd,pr=proj(s),rad=.32*FOC/s[1];c.fillStyle=col;c.beginPath();c.arc(pr[0],pr[1],rad,0,7);c.fill();c.fillStyle='rgba(255,255,255,.35)';c.beginPath();c.arc(pr[0]-rad*.3,pr[1]-rad*.35,rad*.35,0,7);c.fill();c.fillStyle='rgba(0,0,0,.25)';c.fillRect(pr[0]-rad,pr[1]-rad*.1,rad*2,rad*.22);continue}const C=[];let bad=false;for(let k=0;k<8;k++){const p=P(k&1?q[1]:q[0],k&2?q[3]:q[2],k&4?q[5]:q[4]);if(p[1]<NEAR){bad=true;break}C.push(p)}if(bad)continue;const S=C.map(proj),base=CK[q[6]];const F=[[[1,3,7,5],f0,f1,0,-.18],[[0,4,6,2],-f0,-f1,0,-.18],[[2,6,7,3],-f1,f0,0,0],[[0,1,5,4],f1,-f0,0,0],[[4,5,7,6],0,0,1,.22]];for(const fc of F){const ix=fc[0];let mx=0,my=0,mh=0;for(const j of ix){mx+=C[j][3];my+=C[j][4];mh+=C[j][2]}mx/=4;my/=4;mh/=4;if(fc[1]*(mx-CX)+fc[2]*(my-CY)+fc[3]*(mh-CHt)>=0)continue;c.beginPath();ix.forEach((j,n)=>n?c.lineTo(S[j][0],S[j][1]):c.moveTo(S[j][0],S[j][1]));c.closePath();c.fillStyle=fc[4]?shade(base,fc[4]):base;c.fill()}}if(K.fl&1){const p=P(-L/2-.4,0,b+Hb*.5);if(p[1]>NEAR){const pr=proj(p),s=FOC/p[1],fl=.8+Math.random()*.5;c.fillStyle='rgba(255,140,40,.85)';c.beginPath();c.ellipse(pr[0],pr[1],.45*s*fl,.32*s*fl,0,0,7);c.fill();c.fillStyle='rgba(255,240,150,.95)';c.beginPath();c.ellipse(pr[0],pr[1],.22*s*fl,.16*s*fl,0,0,7);c.fill()}}if(K.fl&32){const sc=K.ch>=2?['#ff8a3d','#ff4dc4']:K.ch>=1?['#5ab4ff','#bfe4ff']:['#fff3b0','#ffd23f'];for(const sv of[-1,1]){const p=P(-L*.36,sv*Wd*.5,.12);if(p[1]<NEAR)continue;const pr=proj(p),s=FOC/p[1];c.lineWidth=Math.max(1,.06*s);for(let n=0;n<5;n++){const a=Math.random()*Math.PI-Math.PI,l=(.2+Math.random()*.5)*s*(K.ch>=1?1.4:1);c.strokeStyle=sc[n&1];c.beginPath();c.moveTo(pr[0],pr[1]);c.lineTo(pr[0]+Math.cos(a)*l,pr[1]+Math.sin(a)*l*.6);c.stroke()}}}if(K.fl&2&&hd[1]>NEAR){const pr=proj([hd[0],hd[1],hd[2]+.55]),s=FOC/hd[1];c.fillStyle='#ffd23f';for(let n=0;n<3;n++){const a=now*7+n*2.1;c.beginPath();c.arc(pr[0]+Math.cos(a)*.5*s,pr[1]+Math.sin(a)*.15*s,.09*s,0,7);c.fill()}}if(i!==VIEW&&hd[1]>NEAR&&hd[1]<70){const pr=proj([hd[0],hd[1],hd[2]+.7]);c.font='700 '+Math.max(11,Math.min(22,FOC*.05/hd[1]*10))+'px system-ui';c.textAlign='center';otext(c,R.nm[i],pr[0],pr[1],col,3)}}"

    // scenery beside the road (trees, bushes, pines, snowmen, cacti, rocks); ground point, pixels per metre, kind, size
    "function drawScenery(c,x,y,k,t,z){const s=k*z;if(t===0){c.fillStyle='#6b4a2a';c.fillRect(x-.35*s,y-2.6*s,.7*s,2.6*s);c.fillStyle='#2f7a34';c.beginPath();c.arc(x,y-4*s,2.2*s,0,7);c.fill();c.fillStyle='#3f9444';c.beginPath();c.arc(x-.6*s,y-4.5*s,1.4*s,0,7);c.fill()}else if(t===1){c.fillStyle='#357d36';c.beginPath();c.ellipse(x,y-.7*s,1.6*s,1*s,0,0,7);c.fill();c.fillStyle='#f5e05a';c.beginPath();c.arc(x+.5*s,y-1.2*s,.18*s,0,7);c.arc(x-.6*s,y-.9*s,.18*s,0,7);c.fill()}else if(t===2){c.fillStyle='#5a3c22';c.fillRect(x-.25*s,y-1.2*s,.5*s,1.2*s);for(let n=0;n<3;n++){const yb=y-(1+n*1.7)*s,w=(2.2-n*.55)*s;c.fillStyle='#2a5a46';c.beginPath();c.moveTo(x-w,yb);c.lineTo(x+w,yb);c.lineTo(x,yb-2.4*s);c.closePath();c.fill();c.fillStyle='#f4f8fc';c.beginPath();c.moveTo(x-w*.45,yb-1.3*s);c.lineTo(x+w*.45,yb-1.3*s);c.lineTo(x,yb-2.4*s);c.closePath();c.fill()}}else if(t===3){c.fillStyle='#fbfdff';c.strokeStyle='#b8c6da';c.lineWidth=Math.max(1,.05*s);for(const p of[[.8,.8],[.55,2.1],[.4,3]]){c.beginPath();c.arc(x,y-p[1]*s,p[0]*s,0,7);c.fill();c.stroke()}c.fillStyle='#ff8a3d';c.fillRect(x,y-3.05*s,.4*s,.1*s);c.fillStyle='#2a2f3a';c.fillRect(x-.4*s,y-3.55*s,.8*s,.15*s);c.fillRect(x-.28*s,y-4.1*s,.56*s,.55*s)}else if(t===4){c.fillStyle='#3f8a46';c.strokeStyle='#2a5e30';c.lineWidth=Math.max(1,.06*s);rr(c,x-.4*s,y-4.6*s,.8*s,4.6*s,.4*s);c.fill();c.stroke();rr(c,x-1.4*s,y-3.3*s,.55*s,1.6*s,.27*s);c.fill();c.stroke();c.fillRect(x-1.1*s,y-2.05*s,.8*s,.4*s);rr(c,x+.85*s,y-3.9*s,.55*s,1.8*s,.27*s);c.fill();c.stroke();c.fillRect(x+.3*s,y-2.5*s,.8*s,.4*s)}else{c.fillStyle='#a8723f';c.beginPath();c.moveTo(x-2*s,y);c.lineTo(x-1.4*s,y-1.6*s);c.lineTo(x,y-2.1*s);c.lineTo(x+1.5*s,y-1.3*s);c.lineTo(x+2.1*s,y);c.closePath();c.fill();c.fillStyle='#c48a50';c.beginPath();c.moveTo(x-1.4*s,y-1.6*s);c.lineTo(x,y-2.1*s);c.lineTo(x+.2*s,y-1.2*s);c.closePath();c.fill()}}"

    // an item box floating over the road (spinning rainbow cube with a question mark)
    "function drawBoxS(c,x,y,k,b){const t=performance.now()/1000+b,s=k,h=1.1+Math.sin(t*2.5)*.15,sz=1.25*s*(.85+.15*Math.abs(Math.cos(t*1.7)));c.fillStyle='rgba(0,0,0,.25)';c.beginPath();c.ellipse(x,y,.7*s,.18*s,0,0,7);c.fill();const g=c.createLinearGradient(x-sz/2,y-h*s-sz/2,x+sz/2,y-h*s+sz/2);g.addColorStop(0,'hsla('+((t*90)%360)+',90%,62%,.9)');g.addColorStop(1,'hsla('+((t*90+140)%360)+',90%,55%,.9)');rr(c,x-sz/2,y-h*s-sz/2,sz,sz,sz*.18);c.fillStyle=g;c.fill();c.lineWidth=Math.max(1,sz*.07);c.strokeStyle='rgba(255,255,255,.9)';c.stroke();c.fillStyle='#fff';c.font='900 '+Math.max(6,sz*.7|0)+'px system-ui';c.textAlign='center';c.textBaseline='middle';c.fillText('?',x,y-h*s+sz*.04);c.textBaseline='alphabetic'}"

    // an item lying or flying on the track
    "function drawObjS(c,x,y,k,t){c.fillStyle='rgba(0,0,0,.3)';c.beginPath();c.ellipse(x,y,.5*k,.13*k,0,0,7);c.fill();drawItem(c,x,y-.45*k,1*k,t)}"

    // ---- Pico Kart: drawing the race (one view per person: full screen, top / bottom, or three views + overview) ----
    "function drawRace(c,W,H,dt){const R=RACE;if(!R||!R.ready||!R.fr.length){c.fillStyle='#07080c';c.fillRect(0,0,W,H);c.fillStyle='#8a92a6';c.font='600 '+(H*.03|0)+'px system-ui';c.textAlign='center';c.fillText(R?'Loading the track '+Math.round(100*R.got/R.n)+'%':'Waiting for the race to start',W/2,H/2);engine(0,false);return}const S=raceSample(R),T=THEME[R.th],hum=R.hum;"

    // moves the sparkles, and adds dust behind karts that are off the road (once per frame, shared by every view)
    "for(const K of S.k)if(K.fl&4&&Math.abs(K.fwd)>4&&Math.random()<.6)kburst(K.x-Math.cos(K.hd)*1.2,K.y-Math.sin(K.hd)*1.2,.2,1,[T.dust],2,0,.35,.6);for(const f of KFX){f.t+=dt;f.x+=f.vx*dt;f.y+=f.vy*dt;f.h+=f.vh*dt;if(f.g){f.vh-=9.8*dt;if(f.h<0){f.h=0;f.vh*=-.4}}}KFX=KFX.filter(f=>f.t<f.life);"

    // the views: one, two stacked, or three plus an overview in the fourth corner
    "const V=hum===1?[[0,0,W,H]]:hum===2?[[0,0,W,H/2-2],[0,H/2+2,W,H/2-2]]:[[0,0,W/2-2,H/2-2],[W/2+2,0,W/2-2,H/2-2],[0,H/2+2,W/2-2,H/2-2]];c.fillStyle='#000';c.fillRect(0,0,W,H);V.forEach((v,pi)=>{c.save();c.beginPath();c.rect(v[0],v[1],v[2],v[3]);c.clip();c.translate(v[0],v[1]);drawRaceView(c,v[2],v[3],dt,S,pi,hum<3);c.restore();if(hum>1){c.strokeStyle=PCOL[pi];c.lineWidth=3;c.strokeRect(v[0]+1.5,v[1]+1.5,v[2]-3,v[3]-3)}});"

    // three people: the fourth corner shows the whole track, the standings and the race time
    "if(hum===3)raceOverview(c,W/2+2,H/2+2,W/2-2,H/2-2,S,R);engine(S.k[0].fwd,!(S.k[0].fl&8))}"

    // the overview corner: map with every racer, standings and time
    "function raceOverview(c,x,y,w,h,S,R){const u=Math.sqrt(w/1600*h/900)*1.4,T=THEME[R.th];c.fillStyle='#0d1018';c.fillRect(x,y,w,h);const bb=R.bb,mw=w*.58,sc=Math.min((mw-40)/(bb[1]-bb[0]),(h-40)/(bb[3]-bb[2])),ox=x+20+(mw-40)/2-(bb[0]+bb[1])/2*sc,oy=y+h/2+(bb[2]+bb[3])/2*sc;c.beginPath();for(let i=0;i<R.n;i+=2){const px=ox+R.px[i]*sc,py=oy-R.py[i]*sc;i?c.lineTo(px,py):c.moveTo(px,py)}c.closePath();c.lineJoin='round';c.strokeStyle=T.kerb[0];c.lineWidth=10;c.stroke();c.strokeStyle=T.road[0];c.lineWidth=6;c.stroke();for(let i=3;i>=0;i--){const K=S.k[i];c.fillStyle=R.col[i];c.strokeStyle='#fff';c.lineWidth=2;c.beginPath();c.arc(ox+K.x*sc,oy-K.y*sc,i<R.hum?9:6,0,7);c.fill();c.stroke()}raceStandings(c,x+mw+10,y+70*u,u,S,R);c.textAlign='left';c.font='800 '+(30*u|0)+'px ui-monospace,Menlo,monospace';otext(c,fmtT(S.rt),x+mw+10,y+40*u,'#fff',4*u)}"

    // one person's view: camera behind their kart, the 3D track, everything on it, their overlay
    "function drawRaceView(c,W,H,dt,S,pi,showMap){const R=RACE,T=THEME[R.th],me=S.k[pi],n=R.n,hw=R.w/2;VIEW=pi;"

    // camera: follows this person's heading smoothly (not while spinning), a little wider while boosting
    "if(!R.cams[pi])R.cams[pi]={hd:me.hd};const cam=R.cams[pi];if(me.spin<=0)cam.hd=alerp(cam.hd,me.hd,Math.min(1,dt*6));R.fovk[pi]=lerp(R.fovk[pi],me.fl&1?1:0,Math.min(1,dt*4));CF0=Math.cos(cam.hd);CF1=Math.sin(cam.hd);CX=me.x-CF0*6.3;CY=me.y-CF1*6.3;CHt=2.5;FOC=H*(1.02-.14*R.fovk[pi]);W2=W/2;HZ=H*.4;"

    // sky, then far hills that turn with the camera, then the ground
    "let g=c.createLinearGradient(0,0,0,HZ);g.addColorStop(0,T.sky[0]);g.addColorStop(1,T.sky[1]);c.fillStyle=g;c.fillRect(0,0,W,HZ+2);for(let L=0;L<2;L++){c.fillStyle=T.far[L];c.beginPath();c.moveTo(0,HZ+1);for(let x=0;x<=W+8;x+=8){const a=cam.hd-Math.atan((x-W2)/FOC)+L*1.7,h=L?(.32+.18*Math.sin(5*a+2)+.1*Math.sin(11*a)):(.55+.25*Math.sin(3*a+1)+.15*Math.sin(7*a+2)+.06*Math.sin(17*a));c.lineTo(x,HZ-h*H*(R.th===2?.07:.11)*(L?.7:1))}c.lineTo(W,HZ+1);c.fill()}c.fillStyle=T.g;c.fillRect(0,HZ,W,H-HZ);"

    // every center-line point in camera space, with its sideways direction
    "const cx=new Float32Array(n),cz=new Float32Array(n),nxc=new Float32Array(n),nzc=new Float32Array(n);for(let i=0;i<n;i++){const p=toCam(R.px[i],R.py[i]);cx[i]=p[0];cz[i]=p[1];nxc[i]=R.nx[i]*CF1-R.ny[i]*CF0;nzc[i]=R.nx[i]*CF0+R.ny[i]*CF1}"

    // the road pieces in view, far ones first
    "const seg=[];for(let i=0;i<n;i++){const j=(i+1)%n,zm=Math.max(cz[i],cz[j]);if(zm<NEAR||Math.min(cz[i],cz[j])>330)continue;if(Math.min(Math.abs(cx[i]),Math.abs(cx[j]))>zm*1.7+hw+12)continue;seg.push([i,j,cz[i]+cz[j]])}seg.sort((a,b)=>b[2]-a[2]);"

    // draws each road piece: tyre wall, off-road strip, road, kerbs, and the chequered finish line
    "const E=(i,o,a)=>[cx[i]+nxc[i]*o+nzc[i]*(a||0),cz[i]+nzc[i]*o-nxc[i]*(a||0),0];for(const s of seg){const i=s[0],j=s[1],al=(i>>1)&1;poly3(c,[E(i,-hw-5.4),E(j,-hw-5.4),E(j,hw+5.4),E(i,hw+5.4)],T.wall);poly3(c,[E(i,-hw-4.5),E(j,-hw-4.5),E(j,hw+4.5),E(i,hw+4.5)],T.off[al]);poly3(c,[E(i,-hw),E(j,-hw),E(j,hw),E(i,hw)],T.road[al]);const kc=T.kerb[i&1];poly3(c,[E(i,-hw),E(j,-hw),E(j,-hw+.8),E(i,-hw+.8)],kc);poly3(c,[E(i,hw-.8),E(j,hw-.8),E(j,hw),E(i,hw)],kc);if(i===0)for(let r=0;r<2;r++)for(let q=0;q<8;q++){const o0=-hw+q*hw/4,o1=o0+hw/4;poly3(c,[E(0,o0,r),E(0,o1,r),E(0,o1,r+1),E(0,o0,r+1)],(q+r)&1?'#111':'#f4f4f4')}}"

    // everything standing on the track, sorted far to near: scenery, boxes, items, karts, sparkles
    "const spr=[],add=(X,Y,f)=>{const p=toCam(X,Y);if(p[1]<NEAR+.3||p[1]>260||Math.abs(p[0])>p[1]*1.6+15)return;spr.push([p[1],p[0],f])};for(const s of R.sc)add(s[0],s[1],(x,y,k)=>drawScenery(c,x,y,k,s[2],s[3]));for(let b=0;b<R.bx.length;b++)if(S.bx>>b&1)add(R.bx[b][0],R.bx[b][1],(x,y,k)=>drawBoxS(c,x,y,k,b));for(const o of S.o)add(o[1],o[2],(x,y,k)=>drawObjS(c,x,y,k,o[0]));for(let i=0;i<4;i++){const K=S.k[i],p=toCam(K.x,K.y);if(p[1]>-3&&p[1]<260)spr.push([p[1],p[0],()=>drawKart3D(c,K,i,R)])}for(const f of KFX)add(f.x,f.y,(x,y,k)=>{c.globalAlpha=clamp(1-f.t/f.life,0,1)*.95;c.fillStyle=f.col;c.beginPath();c.arc(x,y-f.h*k,Math.max(1,f.sz*k),0,7);c.fill()});spr.sort((a,b)=>b[0]-a[0]);for(const s of spr){const k=FOC/s[0];c.globalAlpha=clamp((260-s[0])/70,0,1);s[2](W2+s[1]*k,HZ+CHt*k,k)}c.globalAlpha=1;"

    // a light haze on the horizon so far things fade in
    "g=c.createLinearGradient(0,HZ-H*.02,0,HZ+H*.06);g.addColorStop(0,'rgba(255,255,255,0)');g.addColorStop(.4,T.sky[1]+'88');g.addColorStop(1,'rgba(255,255,255,0)');c.fillStyle=g;c.fillRect(0,HZ-H*.02,W,H*.08);"

    // this person's overlay
    "raceHUD(c,W,H,S,R,pi,showMap)}"

    // race screen overlay: item, lap, time, standings, map, speed, countdown, messages
    "function raceHUD(c,W,H,S,R,pi,showMap){const u=Math.sqrt(W/1600*H/900),me=S.k[pi];c.textBaseline='alphabetic';"

    // the item slot (spinning through items while the roulette runs)
    "rr(c,24*u,24*u,120*u,120*u,18*u);c.fillStyle='rgba(10,12,18,.7)';c.fill();c.lineWidth=4*u;c.strokeStyle='rgba(255,255,255,.85)';c.stroke();let it=me.item;if(me.fl&16)it=1+Math.floor(performance.now()/80)%4;if(it)drawItem(c,84*u,88*u,78*u,it);c.textAlign='center';c.font='700 '+(15*u|0)+'px system-ui';if(me.fl&128)otext(c,'HOLDING BEHIND',84*u,166*u,'#f2c94c',4*u);else if(it&&!(me.fl&16))otext(c,'OK use / hold',84*u,166*u,'#d6dbe6',4*u);"

    // lap and race time (top middle)
    "c.font='800 '+(40*u|0)+'px system-ui';otext(c,'LAP '+clamp(me.lap,1,R.laps)+'/'+R.laps,W/2,58*u,'#fff',7*u);c.font='700 '+(26*u|0)+'px ui-monospace,Menlo,monospace';otext(c,fmtT(S.rt),W/2,94*u,'#e8ebf2',5*u);"

    // standings down the left side
    "if(showMap)raceStandings(c,24*u,210*u,u,S,R);"

    // the map (top right): the track and a dot for every racer
    "if(showMap){const mm=230*u,mx=W-mm-24*u,my=24*u,bb=R.bb,sc=Math.min(mm/(bb[1]-bb[0]),mm/(bb[3]-bb[2]))*.86,ox=mx+mm/2-(bb[0]+bb[1])/2*sc,oy=my+mm/2+(bb[2]+bb[3])/2*sc;rr(c,mx,my,mm,mm,16*u);c.fillStyle='rgba(10,12,18,.55)';c.fill();c.beginPath();for(let i=0;i<R.n;i+=2){const x=ox+R.px[i]*sc,y=oy-R.py[i]*sc;i?c.lineTo(x,y):c.moveTo(x,y)}c.closePath();c.lineJoin='round';c.strokeStyle='rgba(255,255,255,.85)';c.lineWidth=6*u;c.stroke();c.strokeStyle=THEME[R.th].road[0];c.lineWidth=3*u;c.stroke();for(let i=3;i>=0;i--){const K=S.k[i];c.fillStyle=R.col[i];c.strokeStyle='#fff';c.lineWidth=2*u;c.beginPath();c.arc(ox+K.x*sc,oy-K.y*sc,(i?6:9)*u,0,7);c.fill();c.stroke()}}"

    // speed and drift charge (bottom left)
    "c.textAlign='left';c.font='800 '+(44*u|0)+'px system-ui';otext(c,Math.round(Math.abs(me.fwd)*3.6),28*u,H-46*u,'#fff',6*u);c.font='700 '+(16*u|0)+'px system-ui';otext(c,'km/h',30*u,H-24*u,'#c9d0db',3*u);if(me.fl&32){const w=180*u,x=130*u,y=H-62*u;rr(c,x,y,w,16*u,8*u);c.fillStyle='rgba(10,12,18,.7)';c.fill();rr(c,x,y,w*clamp(me.ch/2,0,1),16*u,8*u);c.fillStyle=me.ch>=2?'#ff8a3d':me.ch>=1?'#5ab4ff':'#f3e3a0';c.fill();c.font='700 '+(14*u|0)+'px system-ui';otext(c,me.ch>=2?'SUPER TURBO':me.ch>=1?'TURBO':'DRIFT',x,y-6*u,'#fff',3*u)}"

    // place (bottom right)
    "c.textAlign='right';c.font='900 '+(110*u|0)+'px system-ui';otext(c,PLACE[me.place-1]||'',W-30*u,H-30*u,PLC[me.place-1]||'#fff',10*u);if(R.hum>1){c.font='900 '+(34*u|0)+'px system-ui';otext(c,'P'+(pi+1),W-30*u,H-150*u,PCOL[pi],6*u)}"

    // countdown 3, 2, 1, GO (with beeps)
    "c.textAlign='center';if(S.rt<0){const k=Math.ceil(-S.rt/1000);if(k<R.beep[pi]&&k<=3){R.beep[pi]=k;if(pi===0)tone(523,0,.2,'square',.14)}const f=1-(-S.rt/1000-(k-1));c.font='900 '+((150+60*f)*u|0)+'px system-ui';otext(c,String(k),W/2,H*.42,'#fff',12*u)}else if(S.rt<900){c.globalAlpha=1-S.rt/900;c.font='900 '+(170*u|0)+'px system-ui';otext(c,'GO!',W/2,H*.42,'#3ddc84',12*u);c.globalAlpha=1}"

    // messages (LAP 2, FINAL LAP, FINISH!)
    "const now=performance.now();R.toast=R.toast.filter(t=>now-t.t0<1800);R.toast.filter(t=>t.p===pi).slice(-1).forEach(t=>{const a=(now-t.t0)/1800;c.globalAlpha=a<.8?1:(1-a)*5;c.font='900 '+(80*u|0)+'px system-ui';otext(c,t.t,W/2,H*.3,t.col,9*u);c.globalAlpha=1});if(me.fl&8&&!R.toast.some(t=>t.p===pi)){c.font='800 '+(36*u|0)+'px system-ui';otext(c,'Finished '+PLACE[me.place-1]+'  ·  waiting for the others',W/2,H*.2,'#ffd23f',6*u)}"

    // how to quit
    "if(pi===0){c.font='600 '+(14*u|0)+'px system-ui';c.fillStyle='rgba(255,255,255,.55)';c.fillText('PAUSE button on the console: pause menu',W/2,H-14*u)}}"

    // the standings list (place, color, name) at x, y
    "function raceStandings(c,x0,y0,u,S,R){const ord=S.k.map((k,i)=>[k.place,i]).sort((a,b)=>a[0]-b[0]);c.textAlign='left';ord.forEach((o,r)=>{const y=y0+r*40*u,i=o[1];rr(c,x0,y-26*u,170*u,34*u,8*u);c.fillStyle=i<R.hum?'rgba(242,201,76,.25)':'rgba(10,12,18,.55)';c.fill();c.font='800 '+(18*u|0)+'px system-ui';otext(c,PLACE[r],x0+10*u,y-3*u,PLC[r],3*u);c.fillStyle=R.col[i];c.beginPath();c.arc(x0+66*u,y-9*u,7*u,0,7);c.fill();c.font='700 '+(17*u|0)+'px system-ui';otext(c,R.nm[i],x0+80*u,y-3*u,'#fff',3*u)});}"

    // stage colors: platform top, platform body, edge line
    "const SPAL=[{top:'#63b54b',body:'#7a5a3a',edge:'#3f7a2e'},{top:'#aab6da',body:'#47527a',edge:'#7fe0ff'},{top:'#c99a62',body:'#6a4a30',edge:'#e3b25a'}];"

    // a stage layout on its card (platforms arrive from the Pico)
    "function drawStagePreview(i){const cv=$('tc'+i);if(!cv)return;const c=cv.getContext('2d'),g=c.createLinearGradient(0,0,0,320);g.addColorStop(0,STG[i][2][0]);g.addColorStop(1,STG[i][2][1]);c.fillStyle=g;c.fillRect(0,0,540,320);const P=BP[i];if(!P){c.fillStyle='rgba(255,255,255,.5)';c.font='600 22px system-ui';c.textAlign='center';c.fillText('loading',270,170);return}const sc=540/34,ox=270,oy=235,pal=SPAL[i];for(const p of P){const x0=ox+p[0]/100*sc,x1=ox+p[1]/100*sc,y=oy-p[2]/100*sc;if(p[3]){c.fillStyle=pal.body;c.beginPath();c.moveTo(x0,y);c.lineTo(x1,y);c.lineTo(x1-sc,y+3*sc);c.lineTo(x0+sc,y+3*sc);c.closePath();c.fill();c.fillStyle=pal.top;c.fillRect(x0,y,x1-x0,.45*sc)}else{c.fillStyle=pal.top;rr(c,x0,y,x1-x0,.4*sc,.2*sc);c.fill();c.fillStyle=pal.edge;c.fillRect(x0,y+.4*sc,x1-x0,2)}}}"

    // how far into an attack a fighter is: phase (-1 none, 0 wind-up, 1 hitting, 2 recovering) and progress 0..1
    "function atkPhase(ch,atk,st,at){if(st!==3)return[-1,0];const A=ATK[ch][atk]||ATK[ch][0],a1=A[0],a2=A[0]+A[1];if(at<a1)return[0,at/a1];if(at<a2)return[1,(at-a1)/A[1]];return[2,Math.min(1,(at-a2)/A[2])]}"

    // arm angle (0 = forward, up is positive) and length for each fighter's attacks
    "function armPose(ch,atk,ph,pk){const E=k=>k*k*(3-2*k);if(ph<0)return[-1.25,.55];if(ch===0){if(atk===0)return ph===0?[lerp(-1.2,1.3,E(pk)),.55]:ph===1?[lerp(1.3,-.7,E(pk)),.55]:[lerp(-.7,-1.2,pk),.55];return ph===0?[lerp(-1.2,2.4,E(pk)),.55]:ph===1?[lerp(2.4,-1,E(pk)),.55]:[lerp(-1,-1.2,pk),.55]}if(ch===1){if(atk===0)return ph===1?[.05,.72]:[0,.3];return ph===0?[lerp(-1.2,-1.5,pk),.4]:ph===1?[lerp(-.4,1.45,E(Math.min(1,pk*2))),.68]:[lerp(1.45,-1.2,pk),.55]}if(ch===2)return ph===0?[lerp(-1.2,0,E(pk)),.45]:ph===1?[0,.66]:[lerp(0,-1.2,pk),.55];if(ch===3){if(atk===0)return ph===1?[-.2,.62]:[lerp(-1.2,-.3,ph===0?pk:1-pk),.5];return ph===0?[lerp(-1.2,2.5,E(pk)),.55]:ph===1?[lerp(2.5,-1.1,E(pk)),.55]:[lerp(-1.1,-1.2,pk),.55]}if(atk===0)return[-.7,.5];return ph===1?[-.15,.55]:[lerp(-1.2,-.4,ph===0?pk:1-pk),.5]}"

    // draws one fighter (feet at x,y; s pixels per metre); ch character, col player color, face 1 right / -1 left, st state, atk/at attack and time (s), sh shield, t clock, inv invincible, vx speed
    "function drawFighter(c,x,y,s,ch,col,face,st,atk,at,sh,t,inv,vx){const C=FCH[ch][1],dk=shade(C,-.45),big=ch===3?1.18:1,ap=atkPhase(ch,atk,st,at),ph=ap[0],pk=ap[1],pose=armPose(ch,atk,ph,pk),th=pose[0],al=pose[1];if(inv&&Math.floor(t*14)%2)c.globalAlpha=.45;c.save();c.translate(x,y);c.lineCap='round';c.lineJoin='round';c.strokeStyle=col;c.lineWidth=Math.max(2,.06*s);c.beginPath();c.ellipse(0,0,.5*s,.12*s,0,0,7);c.stroke();c.scale(s*face,s);"

    // lightning dash: fading copies trailing behind
    "if(ch===4&&atk===1&&ph===1){for(let k=1;k<4;k++){c.globalAlpha=.18*(4-k)/3;c.fillStyle='#ffe066';rr(c,-.25-k*.7,-1.6,.5,1.5,.2);c.fill()}c.globalAlpha=inv&&Math.floor(t*14)%2?.45:1}"

    // body lean (running forward, being hit backward, dashing)
    "let lean=0;if(st===5)lean=-.35;else if(st===1)lean=.1;else if(ph===1&&ch===4&&atk===1)lean=.45;else if(ph>=0&&ch===3&&atk===0)lean=.22;else if(ph===0&&ch===1&&atk===1)lean=.15;c.rotate(lean);const bob=st===0?Math.sin(t*3+ch)*.02:0;"

    // legs: standing, running, jumping, kicking
    "const run=st===1?Math.sin(t*Math.max(4,Math.abs(vx)/100*2.4)+ch):0,leg=(hx,a,bd)=>{const kx=hx+Math.sin(a)*.42,ky=-.85+Math.cos(a)*.42;c.beginPath();c.moveTo(hx,-.85);c.lineTo(kx,ky);c.lineTo(kx+Math.sin(a-bd)*.43,ky+Math.cos(a-bd)*.43);c.stroke()};c.lineWidth=.17*big;c.strokeStyle=dk;if(st===2){leg(-.06,-.3,.9);leg(.06,.7,1.3)}else if(ch===4&&atk===0&&ph===1){leg(-.06,-.25,0);c.strokeStyle=C;leg(.06,1.5,0);c.strokeStyle=dk}else if(st===5||st===6){leg(-.06,-.25,0);leg(.06,.3,0)}else{leg(-.06,-run*.65,run<0?0:.5);leg(.06,run*.65,run>0?0:.5)}"

    // back arm
    "const sx=0,sy=-1.38+bob;c.lineWidth=.13*big;c.strokeStyle=dk;c.beginPath();c.moveTo(sx,sy);c.lineTo(sx+Math.cos(-1.9+run*.5)*.5,sy-Math.sin(-1.9+run*.5)*.5);c.stroke();"

    // body (wider for Titan) with character trim
    "const bw=.46*big;c.fillStyle=C;c.strokeStyle=dk;c.lineWidth=.05;rr(c,-bw/2,-1.5+bob,bw,.68,.14);c.fill();c.stroke();if(ch===0){c.fillStyle='#c9a14a';c.fillRect(-bw/2,-.98+bob,bw,.07)}else if(ch===4){c.fillStyle='#2a2f3a';c.beginPath();c.moveTo(.04,-1.42+bob);c.lineTo(-.08,-1.18+bob);c.lineTo(.02,-1.18+bob);c.lineTo(-.06,-.96+bob);c.lineTo(.1,-1.24+bob);c.lineTo(0,-1.24+bob);c.closePath();c.fill()}else if(ch===3){c.fillStyle=shade(C,-.25);c.fillRect(-bw/2,-1.5+bob,bw,.14)}"

    // head and headgear
    "const hy=-1.68+bob;if(ch===2){c.fillStyle='#c4501e';c.beginPath();c.arc(-.03,hy,.26,0,7);c.fill();c.beginPath();c.moveTo(-.25,hy-.08);c.lineTo(-.42,hy+.25);c.lineTo(-.1,hy+.1);c.fill()}c.fillStyle='#f1c7a1';c.beginPath();c.arc(.02,hy,.2*big,0,7);c.fill();c.fillStyle='#1d2230';c.beginPath();c.arc(.12,hy-.02,.035,0,7);c.fill();if(ch===0){c.fillStyle='#b8c2cf';c.beginPath();c.arc(.02,hy,.23,Math.PI*.95,Math.PI*2.15);c.closePath();c.fill();c.fillStyle='#2a2f3a';c.fillRect(.02,hy-.05,.22,.05);c.fillStyle=col;c.beginPath();c.ellipse(-.05,hy-.28,.18,.07,-.3,0,7);c.fill()}else if(ch===1){c.fillStyle='#3a2a20';c.beginPath();c.arc(.02,hy-.04,.21,Math.PI,0);c.fill();c.fillStyle='#d63a3a';c.fillRect(-.2,hy-.1,.44,.07);c.beginPath();c.moveTo(-.2,hy-.08);c.lineTo(-.42,hy-.02+Math.sin(t*9)*.04);c.lineTo(-.4,hy+.05+Math.sin(t*9)*.04);c.closePath();c.fill()}else if(ch===2){c.fillStyle='#c4501e';c.beginPath();c.arc(-.02,hy-.02,.25,Math.PI*.9,Math.PI*1.75);c.lineTo(-.02,hy-.02);c.fill()}else if(ch===3){c.fillStyle='#556b4f';c.beginPath();c.arc(.02,hy-.02,.25,Math.PI,0);c.fill();c.fillStyle='#e8e0c8';c.beginPath();c.moveTo(-.18,hy-.12);c.lineTo(-.3,hy-.42);c.lineTo(-.08,hy-.2);c.fill();c.beginPath();c.moveTo(.2,hy-.12);c.lineTo(.32,hy-.42);c.lineTo(.12,hy-.2);c.fill()}else{c.fillStyle='#ffe066';c.beginPath();c.moveTo(-.22,hy-.02);for(let k=0;k<5;k++){c.lineTo(-.2+k*.1,hy-.38-(k&1)*.08);c.lineTo(-.15+k*.1,hy-.14)}c.lineTo(.24,hy-.04);c.closePath();c.fill()}"

    // front arm and the weapon in its hand
    "const hx2=sx+Math.cos(th)*al,hy2=sy-Math.sin(th)*al;c.lineWidth=.14*big;c.strokeStyle=shade(C,-.15);c.beginPath();c.moveTo(sx,sy);c.lineTo(hx2,hy2);c.stroke();const wa=ph>=0?th:th+1.15;if(ch===0){c.strokeStyle='#e4ebf3';c.lineWidth=.09;c.beginPath();c.moveTo(hx2,hy2);c.lineTo(hx2+Math.cos(wa)*1.05,hy2-Math.sin(wa)*1.05);c.stroke();c.strokeStyle='#c9a14a';c.lineWidth=.07;c.beginPath();c.moveTo(hx2-Math.sin(wa)*.15,hy2-Math.cos(wa)*.15);c.lineTo(hx2+Math.sin(wa)*.15,hy2+Math.cos(wa)*.15);c.stroke()}else if(ch===3){const ex=hx2+Math.cos(wa)*.95,ey=hy2-Math.sin(wa)*.95;c.strokeStyle='#7a5a3a';c.lineWidth=.08;c.beginPath();c.moveTo(hx2,hy2);c.lineTo(ex,ey);c.stroke();c.save();c.translate(ex,ey);c.rotate(-wa);c.fillStyle='#80848c';c.strokeStyle='#4a4d55';c.lineWidth=.04;rr(c,-.2,-.32,.4,.64,.06);c.fill();c.stroke();c.restore()}else if(ch===1){c.fillStyle='#d63a3a';c.beginPath();c.arc(hx2,hy2,.15,0,7);c.fill()}else if(ch===2){const fl=.9+Math.sin(t*30)*.15;c.fillStyle='rgba(255,138,61,.9)';c.beginPath();c.arc(hx2,hy2,.13*fl,0,7);c.fill();c.fillStyle='rgba(255,230,120,.95)';c.beginPath();c.arc(hx2,hy2,.07*fl,0,7);c.fill()}else{c.fillStyle='#fff6a0';c.beginPath();c.arc(hx2,hy2,.08,0,7);c.fill()}"

    // attack effects: sweeping arcs, flame burst, punch flash, electric kick
    "if(ph===1){const R0=ch===0?1.55:ch===3?1.6:1.0;c.globalAlpha=.55;if((ch===0||ch===3)||(ch===1&&atk===1)){const st0=ch===0?(atk?2.4:1.3):ch===3?(atk?2.5:-.2):-.4;c.strokeStyle='#ffffff';c.lineWidth=.22;const ccw=-th<-st0;c.beginPath();c.arc(sx,sy,R0,-st0,-th,ccw);c.stroke();c.strokeStyle=col;c.lineWidth=.08;c.beginPath();c.arc(sx,sy,R0+.12,-st0,-th,ccw);c.stroke()}if(ch===2&&atk===0){const fl=Math.sin(t*40)*.08;c.fillStyle='rgba(255,120,40,.8)';c.beginPath();c.moveTo(hx2,hy2);c.lineTo(hx2+1.3,hy2-.45+fl);c.lineTo(hx2+1.45,hy2);c.lineTo(hx2+1.3,hy2+.45-fl);c.closePath();c.fill();c.fillStyle='rgba(255,230,120,.9)';c.beginPath();c.moveTo(hx2,hy2);c.lineTo(hx2+.9,hy2-.2);c.lineTo(hx2+.9,hy2+.2);c.closePath();c.fill()}if(ch===1&&atk===0){c.fillStyle='#fff';c.beginPath();c.arc(hx2+.15,hy2,.22,0,7);c.fill()}if(ch===4&&atk===0){c.strokeStyle='#ffe066';c.lineWidth=.06;c.beginPath();c.moveTo(.5,-.8);for(let k=1;k<6;k++)c.lineTo(.5+k*.13,-.8+(k&1?.15:-.15));c.stroke()}if(ch===4&&atk===1){c.strokeStyle='#ffe066';c.lineWidth=.07;for(let k=0;k<3;k++){c.beginPath();c.moveTo(-.4,-1.6+k*.6);for(let m=1;m<6;m++)c.lineTo(-.4-m*.25,-1.6+k*.6+(m&1?.12:-.12));c.stroke()}}c.globalAlpha=1}"

    // fireball being thrown: a glowing ball in the hand
    "if(ch===2&&atk===1&&ph===0){c.fillStyle='rgba(255,140,40,.8)';c.beginPath();c.arc(hx2+.2,hy2,.18+.15*pk,0,7);c.fill()}"

    // dizzy: stars circling the head
    "if(st===6){c.fillStyle='#ffe066';for(let k=0;k<3;k++){const a=t*6+k*2.1;c.beginPath();c.arc(Math.cos(a)*.35,hy-.4+Math.sin(a)*.08,.07,0,7);c.fill()}}"

    // hit: white impact lines
    "if(st===5){c.strokeStyle='rgba(255,255,255,.8)';c.lineWidth=.05;for(let k=0;k<4;k++){const a=k*1.6+t*20;c.beginPath();c.moveTo(Math.cos(a)*.6,-1+Math.sin(a)*.6);c.lineTo(Math.cos(a)*.95,-1+Math.sin(a)*.95);c.stroke()}}"

    // shield bubble (shrinks as the shield wears out)
    "if(st===4){const r=(.55+.6*clamp(sh,0,100)/100)*big;c.fillStyle=col+'44';c.strokeStyle=col;c.lineWidth=.07;c.beginPath();c.arc(0,-.95,r,0,7);c.fill();c.stroke();c.fillStyle='rgba(255,255,255,.35)';c.beginPath();c.arc(-r*.35,-.95-r*.4,r*.18,0,7);c.fill()}c.restore();c.globalAlpha=1}"

    // ---- Brawl Arena: fight data from the Pico ----
    "let BFX=[],SHAKE=0;"

    // a new fight: stage, platforms, fighters, colors, lives, time limit
    "H.bs=d=>{const F={s:d.s,hum:d.hum||1,pl:d.pl.split(';').map(s=>s.split(',').map(Number)),ch:d.ch.split(',').map(Number),col:d.col.split(','),stk:d.stk,tl:d.tl,fr:[],dtE:16.7,cam:null,beep:9,done:false,toast:[]};let e=0;for(const p of F.pl)e=Math.max(e,Math.abs(p[0]),Math.abs(p[1]));F.edge=e/100;FIGHT=F;BFX=[];SHAKE=0};"

    // one fight frame: every fighter and every fireball
    "H.bf=d=>{syncAdd(d.t);const F=FIGHT;if(!F)return;const f={t:d.t/1000,ft:d.ft,f:d.f.split(';').map(s=>s.split(',').map(Number)),p:d.p?d.p.split(';').map(s=>s.split(',').map(Number)):[]};const L=F.fr[F.fr.length-1];if(L){if(f.t<=L.t)return;F.dtE=F.dtE*.9+Math.min(f.t-L.t,100)*.1}F.fr.push(f);if(F.fr.length>40)F.fr.shift()};"

    // the fight as it was a moment ago, mixed between the two frames around that time (no mixing across a respawn)
    "function fightSample(F){const fr=F.fr,tt=pnow()-clamp(F.dtE*2.5,30,160);let a=fr[0],b=fr[0];for(let i=fr.length-1;i>=0;i--){if(fr[i].t<=tt){a=fr[i];b=fr[i+1]||fr[i];break}}const al=b.t>a.t?clamp((tt-a.t)/(b.t-a.t),0,1):0;return{ft:lerp(a.ft,b.ft,al),f:b.f.map((q,i)=>{const p=a.f[i]||q,jp=Math.abs(p[0]-q[0])+Math.abs(p[1]-q[1])>300,sa=p[3]===q[3]&&p[4]===q[4];return{x:(jp?q[0]:lerp(p[0],q[0],al))/100,y:(jp?q[1]:lerp(p[1],q[1],al))/100,face:q[2],st:q[3],atk:q[4],at:(sa?lerp(p[5],q[5],al):q[5])/1000,dmg:q[6],stk:q[7],sh:q[8],inv:q[9],vx:q[10]}}),p:b.p.map(q=>[q[0]/100,q[1]/100,q[2],q[3]])}}"

    // sparks at a spot: how many, colors, speed, size, life
    "function bburst(x,y,n,cols,sp,sz,life){for(let i=0;i<n;i++){const a=Math.random()*7,v=sp*(.3+Math.random()*.7);BFX.push({x,y,vx:Math.cos(a)*v,vy:Math.sin(a)*v,t:0,life:life*(.6+Math.random()*.6),col:cols[i%cols.length],sz,k:0})}}"

    // a fighter's name: P1-P3 for people, CPU for computer fighters
    "function fname(i){const h=FIGHT?FIGHT.hum:1;return i<h?'P'+(i+1):'CPU '+(i-h+1)}"

    // a big message in the middle of the fight screen
    "function ftoast(t,col){if(FIGHT)FIGHT.toast.push({t,col,t0:performance.now()})}"

    // fight events: hits, blocks, knock-outs, shield breaks, GO, fireballs
    "H.be=d=>{const F=FIGHT;if(!F)return;const L=F.fr[F.fr.length-1];if(d.e===1){const x=d.x/100,y=d.y/100;bburst(x,y,8+d.d,['#ffffff','#ffe066',F.col[d.a]],6+d.d*.4,.08,.35);BFX.push({x,y:y+.5,vx:0,vy:2,t:0,life:.8,col:d.h?'#ff8a3d':'#ffffff',txt:d.d+'%',k:1});SHAKE=Math.max(SHAKE,d.h?.45:.15);const v=d.h?.5:.3;noise(0,d.h?.25:.12,d.h?600:1500,'lowpass',v);tone(d.h?160:240,0,d.h?.25:.12,'square',v*.4,d.h?60:120)}else if(d.e===2){bburst(d.x/100,d.y/100,10,['#9ad0ff','#ffffff'],5,.06,.3);tone(1400,0,.06,'square',.12);tone(1900,.03,.06,'square',.08)}else if(d.e===3){BFX.push({x:d.x/100,y:d.y/100,vx:0,vy:0,k:2,t:0,life:.9,col:F.col[d.v]});SHAKE=1.2;noise(0,.9,300,'lowpass',.9);tone(120,0,.8,'sawtooth',.2,40);ftoast(d.o?fname(d.v)+' OUT':'KO!',F.col[d.v])}else if(d.e===4){if(L){const q=L.f[d.v];bburst(q[0]/100,q[1]/100+1,24,['#ffffff','#9ad0ff',F.col[d.v]],7,.09,.6)}noise(0,.5,3000,'highpass',.5);tone(900,0,.4,'triangle',.15,200)}else if(d.e===6){ftoast('FIGHT!','#ff4d5e');tone(784,0,.15,'square',.14);tone(1046,.15,.5,'square',.14)}else if(d.e===7){noise(0,.3,900,'bandpass',.4);tone(300,0,.25,'sawtooth',.08,600)}};"

    // the fight results table
    "H.bx=d=>{if(FIGHT)FIGHT.done=true;const rows=d.r.split(';').map(s=>s.split(',').map(Number)).sort((a,b)=>a[2]-b[2]||a[0]-b[0]),me=rows.find(r=>r[0]===0);const hum=FIGHT?FIGHT.hum:1,w=rows[0];$('bres_t').textContent=w&&w[0]<hum?fname(w[0])+' WINS!':'THE COMPUTER WINS';$('bres').innerHTML='<tr><th>Place</th><th>Fighter</th><th>Character</th><th>KOs</th><th>Falls</th><th>Damage dealt</th></tr>'+rows.map(r=>`<tr class='${r[0]<hum?'me':''}'><td style='color:${PLC[r[2]-1]};font-weight:800'>${PLACE[r[2]-1]}</td><td><span class='cdot' style='background:${PCOL[r[0]]}'></span>${fname(r[0])}</td><td>${FCH[r[1]][0]}</td><td>${r[3]}</td><td>${r[4]}</td><td>${r[5]}%</td></tr>`).join('')};"

    // a gear wheel (Clockwork Ruins background)
    "function gear(c,x,y,r,n,rot,col){c.fillStyle=col;c.beginPath();for(let i=0;i<n*2;i++){const a=rot+i*Math.PI/n,rr2=i&1?r*.84:r;c.lineTo(x+Math.cos(a-.12)*rr2,y+Math.sin(a-.12)*rr2);c.lineTo(x+Math.cos(a+.12)*rr2,y+Math.sin(a+.12)*rr2)}c.closePath();c.fill();c.fillStyle='rgba(0,0,0,.25)';c.beginPath();c.arc(x,y,r*.35,0,7);c.fill()}"

    // the stage background (moves a little with the camera for depth)
    "function brawlBG(c,W,H,st,cx,t){const P=STG[st][2],g=c.createLinearGradient(0,0,0,H);g.addColorStop(0,P[0]);g.addColorStop(1,P[1]);c.fillStyle=g;c.fillRect(0,0,W,H);const r=srand(st*31+7);if(st===0){c.fillStyle='rgba(255,244,200,.9)';c.beginPath();c.arc(W*.82-cx*3,H*.18,H*.07,0,7);c.fill();c.fillStyle='rgba(255,255,255,.75)';for(let k=0;k<5;k++){const x=((r()*W*1.4+t*12*(1+k*.2)-cx*6)%(W*1.4)+W*1.4)%(W*1.4)-W*.2,y=H*(.08+r()*.25);c.beginPath();c.ellipse(x,y,H*.09,H*.03,0,0,7);c.ellipse(x+H*.05,y-H*.02,H*.06,H*.03,0,0,7);c.fill()}for(let L=0;L<2;L++){c.fillStyle=L?'#5d9a5a':'#7fb56f';c.beginPath();c.moveTo(0,H);for(let x=0;x<=W+10;x+=10){const a=(x+cx*(L?14:7))/W;c.lineTo(x,H*(L?.74:.66)-H*.06*Math.sin(a*5+L*2)-H*.03*Math.sin(a*13+L))}c.lineTo(W,H);c.fill()}}else if(st===1){c.fillStyle='#fff';for(let k=0;k<90;k++){const x=r()*W,y=r()*H*.6;c.globalAlpha=.3+.5*Math.abs(Math.sin(t*1.5+k));c.fillRect(x,y,2,2)}c.globalAlpha=1;for(let k=0;k<11;k++){const w=W*(.05+r()*.05),h=H*(.25+r()*.45),x=((k/11*W*1.3-cx*8)%(W*1.3)+W*1.3)%(W*1.3)-W*.15;c.fillStyle='#161d3e';c.fillRect(x,H-h,w,h);c.fillStyle='rgba(255,220,140,.5)';for(let yy=H-h+10;yy<H-10;yy+=18)for(let xx=x+6;xx<x+w-6;xx+=14)if(r()<.35)c.fillRect(xx,yy,5,7)}c.fillStyle='rgba(220,225,255,.18)';for(let k=0;k<7;k++){c.beginPath();c.ellipse(((k*W/5-cx*12+t*8)%(W*1.4)+W*1.4)%(W*1.4)-W*.2,H*.93,W*.16,H*.06,0,0,7);c.fill()}}else{gear(c,W*.18-cx*5,H*.32,H*.2,12,t*.15,'rgba(30,18,10,.55)');gear(c,W*.36-cx*5,H*.55,H*.12,9,-t*.25,'rgba(30,18,10,.5)');gear(c,W*.82-cx*5,H*.28,H*.24,14,-t*.1,'rgba(30,18,10,.5)');for(let k=0;k<6;k++){const x=((k/6*W*1.2-cx*9)%(W*1.2)+W*1.2)%(W*1.2)-W*.1;c.fillStyle='rgba(40,25,15,.6)';c.fillRect(x,H*.45,W*.035,H*.55);c.fillRect(x-W*.008,H*.43,W*.051,H*.03)}}}"

    // draws the fight: camera, background, platforms, fireballs, fighters, sparks, overlay
    "function drawFight(c,W,H,dt){const F=FIGHT;engine(0,false);if(!F||!F.fr.length){c.fillStyle='#07080c';c.fillRect(0,0,W,H);c.fillStyle='#8a92a6';c.font='600 '+(H*.03|0)+'px system-ui';c.textAlign='center';c.fillText('Waiting for the fight to start',W/2,H/2);return}const S=fightSample(F),t=performance.now()/1000,E=F.edge;"

    // camera: keeps every fighter in view, zooming in when they are close
    "let a=1e9,b=-1e9,e=1e9,f=-1e9;for(const q of S.f){if(q.st>=7)continue;a=Math.min(a,q.x);b=Math.max(b,q.x);e=Math.min(e,q.y);f=Math.max(f,q.y+1.8)}if(a>b){a=-5;b=5;e=0;f=4}a=Math.max(a,-E-7);b=Math.min(b,E+7);e=Math.max(e,-4);f=Math.min(f,17);const tw=clamp(Math.max(b-a+12,(f-e+7)*W/H,18),18,E*2+22),tx=(a+b)/2,ty=(e+f)/2+.4;if(!F.cam)F.cam={x:tx,y:ty,w:tw};const kk=Math.min(1,dt*3.5);F.cam.x=lerp(F.cam.x,tx,kk);F.cam.y=lerp(F.cam.y,ty,kk);F.cam.w=lerp(F.cam.w,tw,kk);const s=W/F.cam.w,ox=W/2-F.cam.x*s+(Math.random()-.5)*SHAKE*s*.5,oy=H/2+F.cam.y*s+(Math.random()-.5)*SHAKE*s*.35;SHAKE=Math.max(0,SHAKE-dt*2.5);const X=x=>ox+x*s,Y=y=>oy-y*s;brawlBG(c,W,H,F.s,F.cam.x,t);"

    // platforms (the bridge on Clockwork Ruins slides back and forth)
    "const pal=SPAL[F.s],dxs=F.pl.map(p=>p[5]>0?p[4]/100*Math.sin(2*Math.PI*Math.max(S.ft,0)/p[5]):0);F.pl.forEach((p,i)=>{const x0=X(p[0]/100+dxs[i]),x1=X(p[1]/100+dxs[i]),y=Y(p[2]/100);if(p[3]){const gg=c.createLinearGradient(0,y,0,y+3*s);gg.addColorStop(0,pal.body);gg.addColorStop(1,shade(pal.body,-.5));c.fillStyle=gg;c.beginPath();c.moveTo(x0,y);c.lineTo(x1,y);c.lineTo(x1-1.2*s,y+3*s);c.lineTo(x0+1.2*s,y+3*s);c.closePath();c.fill();c.fillStyle=pal.top;c.fillRect(x0,y,x1-x0,.4*s);c.fillStyle=pal.edge;c.fillRect(x0,y+.4*s,x1-x0,Math.max(2,.06*s))}else{c.fillStyle=p[4]?'#c9a14a':pal.top;rr(c,x0,y,x1-x0,.38*s,.15*s);c.fill();c.fillStyle=pal.edge;c.fillRect(x0+.1*s,y+.38*s,x1-x0-.2*s,Math.max(2,.06*s));if(p[4]){c.fillStyle='#6a4a30';for(let k=x0+.6*s;k<x1-.3*s;k+=1.2*s){c.beginPath();c.arc(k,y+.19*s,.1*s,0,7);c.fill()}}}});"

    // shadows on the platform under each fighter
    "for(const q of S.f){if(q.st>=7)continue;let top=-99;F.pl.forEach((p,i)=>{const py=p[2]/100;if(py<=q.y+.05&&py>top&&q.x>p[0]/100+dxs[i]&&q.x<p[1]/100+dxs[i])top=py});if(top>-99){const k=clamp(1-(q.y-top)/8,.2,1);c.fillStyle='rgba(0,0,0,'+(.3*k)+')';c.beginPath();c.ellipse(X(q.x),Y(top),.55*s*k,.12*s*k,0,0,7);c.fill()}}"

    // fireballs with a flame trail
    "for(const p of S.p){const x=X(p[0]),y=Y(p[1]);for(let k=4;k>=0;k--){c.fillStyle=k?'rgba(255,'+(90+k*20)+',40,'+(.5-k*.08)+')':'#fff3b0';c.beginPath();c.arc(x-p[2]*k*.22*s,y,(.38-k*.05)*s*(k?1:.55),0,7);c.fill()}}"

    // fighters (the player drawn last, on top), with name markers
    "const order=[3,2,1,0];for(const i of order){const q=S.f[i];if(q.st>=7)continue;drawFighter(c,X(q.x),Y(q.y),s,F.ch[i],F.col[i],q.face,q.st,q.atk,q.at,q.sh,t,q.inv,q.vx);const mx=X(q.x),my=Y(q.y+2.25)-(q.st===4?.3*s:0);c.fillStyle=F.col[i];c.beginPath();c.moveTo(mx-.18*s,my-.25*s);c.lineTo(mx+.18*s,my-.25*s);c.lineTo(mx,my);c.closePath();c.fill();c.font='800 '+Math.max(11,.38*s|0)+'px system-ui';c.textAlign='center';otext(c,i<F.hum?'P'+(i+1):'CPU',mx,my-.33*s,F.col[i],Math.max(2,.08*s));if(mx<0||mx>W||my<0||my>H){const ex=clamp(mx,30,W-30),ey=clamp(my,30,H-30);c.fillStyle=F.col[i];c.beginPath();c.arc(ex,ey,18,0,7);c.fill();c.fillStyle='#fff';c.font='800 13px system-ui';c.textBaseline='middle';c.fillText(i<F.hum?'P'+(i+1):'C',ex,ey);c.textBaseline='alphabetic'}}"

    // sparks, damage numbers and knock-out flashes
    "for(const p of BFX){p.t+=dt;p.x+=p.vx*dt;p.y+=p.vy*dt;if(!p.k)p.vy-=8*dt}BFX=BFX.filter(p=>p.t<p.life);for(const p of BFX){const al=clamp(1-p.t/p.life,0,1);c.globalAlpha=al;if(p.k===0){c.fillStyle=p.col;c.beginPath();c.arc(X(p.x),Y(p.y),Math.max(1.5,p.sz*s),0,7);c.fill()}else if(p.k===1){c.font='900 '+Math.max(12,.6*s|0)+'px system-ui';c.textAlign='center';otext(c,p.txt,X(p.x),Y(p.y),p.col,Math.max(2,.1*s))}else{const ex=clamp(X(p.x),0,W),ey=clamp(Y(p.y),0,H),r=(.2+p.t/p.life)*H*.45;const gg=c.createRadialGradient(ex,ey,0,ex,ey,r);gg.addColorStop(0,'rgba(255,255,255,.95)');gg.addColorStop(.35,p.col);gg.addColorStop(1,'rgba(0,0,0,0)');c.fillStyle=gg;c.beginPath();c.arc(ex,ey,r,0,7);c.fill()}}c.globalAlpha=1;fightHUD(c,W,H,S,F)}"

    // fight overlay: damage panels, lives, timer, countdown, messages
    "function fightHUD(c,W,H,S,F){const u=H/900,pw=250*u,ph=100*u,gap=18*u,x0=W/2-(pw*4+gap*3)/2,y0=H-ph-18*u,t=performance.now()/1000;c.textBaseline='alphabetic';S.f.forEach((q,i)=>{const x=x0+i*(pw+gap),out=q.st===8;rr(c,x,y0,pw,ph,14*u);c.fillStyle='rgba(10,12,18,.8)';c.fill();c.lineWidth=3*u;c.strokeStyle=F.col[i];c.stroke();c.save();rr(c,x+8*u,y0+8*u,84*u,84*u,10*u);c.clip();c.fillStyle=out?'#222':'#1a1f2b';c.fillRect(x+8*u,y0+8*u,84*u,84*u);if(out)c.globalAlpha=.35;drawFighter(c,x+50*u,y0+132*u,62*u,F.ch[i],F.col[i],1,0,0,0,0,t,0,0);c.restore();c.globalAlpha=1;c.textAlign='left';c.font='700 '+(15*u|0)+'px system-ui';otext(c,fname(i)+'  '+FCH[F.ch[i]][0],x+102*u,y0+26*u,F.col[i],3*u);const dm=q.dmg,dc=dm<40?'#ffffff':dm<80?'#ffd23f':dm<120?'#ff8a3d':'#ff4d5e';c.font='900 '+(42*u|0)+'px system-ui';otext(c,out?'OUT':dm+'%',x+100*u,y0+70*u,out?'#6a7080':dc,5*u);for(let k=0;k<F.stk;k++){c.fillStyle=k<q.stk?F.col[i]:'rgba(255,255,255,.15)';c.beginPath();c.arc(x+110*u+k*20*u,y0+86*u,6.5*u,0,7);c.fill()}});c.textAlign='center';if(S.ft>=0){const rem=Math.max(0,F.tl-S.ft/1000),m=Math.floor(rem/60),sc=Math.floor(rem%60);c.font='800 '+(40*u|0)+'px ui-monospace,Menlo,monospace';otext(c,m+':'+(sc<10?'0':'')+sc,W/2,58*u,rem<10?'#ff4d5e':'#ffffff',6*u)}else{const k=Math.ceil(-S.ft/1000);if(k<F.beep&&k<=3){F.beep=k;tone(523,0,.2,'square',.14)}const f=1-(-S.ft/1000-(k-1));c.font='900 '+((150+60*f)*u|0)+'px system-ui';otext(c,String(k),W/2,H*.42,'#fff',12*u)}const now=performance.now();F.toast=F.toast.filter(q=>now-q.t0<1500).slice(-1);F.toast.forEach(q=>{const a=(now-q.t0)/1500;c.globalAlpha=a<.75?1:(1-a)*4;c.font='900 '+(90*u|0)+'px system-ui';otext(c,q.t,W/2,H*.32,q.col,10*u);c.globalAlpha=1});c.font='600 '+(14*u|0)+'px system-ui';c.fillStyle='rgba(255,255,255,.55)';c.fillText('Stick: move, up jump, down drop  ·  OK quick  ·  HEAVY  ·  SHIELD  ·  PAUSE button: menu',W/2,y0-12*u)}"

    // ---- menus: background and the two game pictures ----
    "function drawBack(c,W,H,t){c.fillStyle='#07080c';c.fillRect(0,0,W,H);const tint=G.m===1?'61,139,255':G.m===2?'255,77,94':'242,201,76',g=c.createRadialGradient(W/2,H*.45,0,W/2,H*.45,Math.max(W,H)*.7);g.addColorStop(0,'rgba('+tint+',.16)');g.addColorStop(1,'rgba(0,0,0,0)');c.fillStyle=g;c.fillRect(0,0,W,H);c.strokeStyle='rgba(255,255,255,.035)';c.lineWidth=1;const sp=H/14,o=(t*18)%sp;c.beginPath();for(let x=-sp+o;x<W+sp;x+=sp){c.moveTo(x,0);c.lineTo(x-H*.3,H)}for(let y=o;y<H;y+=sp){c.moveTo(0,y);c.lineTo(W,y)}c.stroke()}"

    // ---- the drawing loop (once per screen refresh) ----
    "let LT=performance.now();"

    // draws the race, the fight or the menu background; animates the chosen fighters and the controller check; updates the link dot
    "function frame(){requestAnimationFrame(frame);const now=performance.now(),dt=Math.min(.1,(now-LT)/1000);LT=now;const cv=$('cv'),dpr=Math.min(window.devicePixelRatio||1,1.5),W=Math.round(cv.clientWidth*dpr),H=Math.round(cv.clientHeight*dpr);if(!W||!H)return;if(cv.width!==W||cv.height!==H){cv.width=W;cv.height=H}const c=cv.getContext('2d');if(SCR==='play'&&G.m===1)drawRace(c,W,H,dt);else if(SCR==='play'&&G.m===2)drawFight(c,W,H,dt);else{drawBack(c,W,H,now/1000);engine(0,false)}const t=now/1000;if(SCR==='bchar'){for(let p=G.nh-1;p>=0;p--){const e=$('fc'+G.pk[p]);if(!e)continue;const x=e.getContext('2d'),cy=(t+p*.8)%3.2,atk=cy<1.6?0:1,at=cy%1.6-.4,A=ATK[G.pk[p]][atk],busy=at>=0&&at<A[0]+A[1]+A[2];x.fillStyle='#0d1018';x.fillRect(0,0,300,300);drawFighter(x,140,250,95,G.pk[p],PCOL[p],1,busy?3:0,atk,busy?at:0,0,t,0,0)}}if(SCR==='check')drawCtl($('chk_c').getContext('2d'),420,260,G.need,t);linkShow(now)}"

    // ---- start: build the screens, then listen to the console ----
    "document.querySelectorAll('.logo').forEach(e=>e.innerHTML=LOGO);buildHome();drawTileArt();buildVeh();buildCourses();buildChars();buildStages();requestAnimationFrame(frame);"

    // served by the console: open the event stream (the browser reconnects by itself if it drops); opened as a file: explain how to connect
    "let ES=null,ESAT=0;function esOpen(){if(ES)ES.close();ESAT=performance.now();ES=new EventSource('/events');Object.keys(H).forEach(n=>ES.addEventListener(n,e=>{try{dispatch(n,JSON.parse(e.data))}catch(x){}}))}"

    // connect, and reconnect on its own: nothing heard for 3 s means the stream is stuck, so open a fresh one (the console sends the whole screen again)
    "if(location.protocol==='http:'){esOpen();setInterval(()=>{const n=performance.now();if(n-Math.max(LASTMSG,ESAT)>3000)esOpen()},1000)}else{scr('home','Not connected');pop('Join the PicoConsole Wi-Fi and open http://192.168.22.1 to use the console.',600000)}"

    // end of the page
    "</script></body></html>";




// ====================== WEB SERVER (HTTP on port 80) ===================================


// the page is sent in pieces this big (lwIP's memory is only ~4 KB, smaller than the page)
#define PAGE_CHUNK 1024

// how many page downloads can be in progress at once
#define PAGE_SLOTS 4

// one page download in progress: which connection, and how many bytes are already sent
typedef struct { struct tcp_pcb *pcb; uint32_t sent; } page_job_t;

// table of page downloads in progress (pcb == NULL means the slot is free)
static page_job_t page_jobs[PAGE_SLOTS];

// true if 'arg' points at one of the page_jobs slots
static bool is_page_job(void *arg) {

    // compare the pointer with the start and end of the table
    return arg >= (void *)&page_jobs[0] && arg < (void *)&page_jobs[PAGE_SLOTS];
}

// called if a browser connection breaks; lwIP has already freed it
static void web_err(void *arg, err_t err) {

    // if it was the live-events connection, forget it
    if (arg != NULL && arg == sse_pcb) sse_pcb = NULL;

    // if it was a page download, free its slot
    if (is_page_job(arg)) ((page_job_t *)arg)->pcb = NULL;
}

// sends the next pieces of the page; closes the connection once everything is queued
static void page_continue(page_job_t *job) {

    // total page size in bytes (without the ending zero)
    const uint32_t total = sizeof PAGE - 1;

    // keep going while there is page left to send
    while (job->sent < total) {

        // bytes left to send
        uint32_t len = total - job->sent;

        // no more than one chunk at a time
        if (len > PAGE_CHUNK) len = PAGE_CHUNK;

        // no more than lwIP has room for right now
        if (len > tcp_sndbuf(job->pcb)) len = tcp_sndbuf(job->pcb);

        // no room at all → wait for the browser to confirm earlier pieces
        if (len == 0) break;

        // queue this piece (lwIP copies it into its own memory)
        if (tcp_write(job->pcb, PAGE + job->sent, (u16_t)len, TCP_WRITE_FLAG_COPY) != ERR_OK) break;

        // count it as sent
        job->sent += len;
    }

    // push the queued pieces onto the network
    tcp_output(job->pcb);

    // whole page queued → close (lwIP finishes sending first) and free the slot
    if (job->sent >= total) {

        // stop calling us back for this connection
        tcp_arg(job->pcb, NULL);

        // remove the "piece confirmed" callback
        tcp_sent(job->pcb, NULL);

        // remove the backup timer callback
        tcp_poll(job->pcb, NULL, 0);

        // close politely
        tcp_close(job->pcb);

        // slot is free again
        job->pcb = NULL;
    }
}

// called by lwIP when the browser confirms it received some of our data
static err_t page_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {

    // there is room again: send the next pieces
    if (is_page_job(arg)) page_continue((page_job_t *)arg);

    // all good
    return ERR_OK;
}

// called by lwIP about twice a second as a backup in case a "sent" callback was missed
static err_t page_poll(void *arg, struct tcp_pcb *pcb) {

    // try to send more of the page
    if (is_page_job(arg)) page_continue((page_job_t *)arg);

    // all good
    return ERR_OK;
}

// called when a browser sends a request (or closes the connection)
static err_t web_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    
    // p == NULL means the browser closed the connection
    if (p == NULL) {

        // forget it if it was the event stream
        if (pcb == sse_pcb) sse_pcb = NULL;

        // free its page-download slot if it had one
        if (is_page_job(arg)) ((page_job_t *)arg)->pcb = NULL;

        // stop all callbacks for this connection
        tcp_arg(pcb, NULL);

        // close our side too
        tcp_close(pcb);

        // done
        return ERR_OK;
    }

    // room for the first line of the request, e.g. "GET /events HTTP/1.1"
    char req[64];

    // copy the start of the request
    u16_t n = pbuf_copy_partial(p, req, sizeof req - 1, 0);

    // end the string
    req[n] = 0;

    // tell lwIP we have read the data so it can receive more
    tcp_recved(pcb, p->tot_len);

    // free the request buffer
    pbuf_free(p);

    // the page's mouse opened, turned or closed the controller guide: "GET /ui?h=N" (0 = closed, 1-6 = a page)
    if (strncmp(req, "GET /ui?h=", 10) == 0) {

        // the page number asked for
        int h = atoi(req + 10);

        // the main loop picks it up on the home screen
        if (h >= 0 && h <= 6) ui_help_req = h;

        // an empty answer
        static const char ok[] = "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n";

        // send it
        tcp_write(pcb, ok, sizeof ok - 1, 0);

        // close the connection
        tcp_close(pcb);

        // done
        return ERR_OK;
    }

    // the page asks for the live stream
    if (strncmp(req, "GET /events", 11) == 0) {

        // headers for Server-Sent Events: keep the connection open and don't cache
        static const char hdr[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n";

        // send the headers
        tcp_write(pcb, hdr, sizeof hdr - 1, 0);

        // push them out now
        tcp_output(pcb);

        // if another viewer (or this page's stalled older stream) was connected, drop it at once so its stuck data frees the memory
        if (sse_pcb && sse_pcb != pcb) { tcp_arg(sse_pcb, NULL); tcp_abort(sse_pcb); }

        // this connection now receives the live data
        sse_pcb = pcb;

        // remember which pcb this is for the error callback
        tcp_arg(pcb, pcb);

        // the main loop sends this page the current screen
        link_hello = true;

        // keep the connection open
        return ERR_OK;
    }

    // the main page "/"
    if (strncmp(req, "GET / ", 6) == 0) {

        // header with the page length so the browser knows when it's complete
        char hdr[128];

        // fill in the header
        int h = snprintf(hdr, sizeof hdr, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-store\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)(sizeof PAGE - 1));

        // send the header (copied, because hdr is a local variable)
        tcp_write(pcb, hdr, h, TCP_WRITE_FLAG_COPY);

        // look for a free page-download slot
        for (int i = 0; i < PAGE_SLOTS; i++) {
            // skip slots that are busy
            if (page_jobs[i].pcb != NULL) continue;

            // claim it for this connection
            page_jobs[i].pcb = pcb;

            // nothing of the page sent yet
            page_jobs[i].sent = 0;

            // lwIP hands this slot back to us in the callbacks
            tcp_arg(pcb, &page_jobs[i]);

            // call page_sent each time the browser confirms data
            tcp_sent(pcb, page_sent);

            // call page_poll every ~0.5 s as a backup
            tcp_poll(pcb, page_poll, 1);

            // send the first pieces now
            page_continue(&page_jobs[i]);

            // done for now; the callbacks send the rest
            return ERR_OK;
        }

        // all slots busy (very unlikely) → just close; the browser can refresh
        tcp_close(pcb);

        // done
        return ERR_OK;
    }

    // anything else (e.g. /favicon.ico) → "not found"
    static const char nf[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";

    // send the 404
    tcp_write(pcb, nf, sizeof nf - 1, 0);

    // close the connection
    tcp_close(pcb);

    // done
    return ERR_OK;
}

// called when a browser opens a new connection
static err_t web_accept(void *arg, struct tcp_pcb *pcb, err_t err) {

    // ignore failed connections
    if (err != ERR_OK || pcb == NULL) return ERR_VAL;

    // send small packets immediately (no waiting to bundle them): every millisecond counts
    tcp_nagle_disable(pcb);

    // call web_recv when the browser sends something
    tcp_recv(pcb, web_recv);

    // call web_err if the connection breaks
    tcp_err(pcb, web_err);

    // accept the connection
    return ERR_OK;
}

// starts listening for browsers on port 80
static void web_start(void) {

    // create a TCP "socket"
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);

    // use port 80 (the default for http://)
    tcp_bind(pcb, IP_ANY_TYPE, 80);

    // switch it to listening mode (returns a new, smaller pcb)
    pcb = tcp_listen_with_backlog(pcb, 4);

    // call web_accept for each new browser connection
    tcp_accept(pcb, web_accept);
}


// ====================== WI-FI ACCESS POINT ===================================

// turns on Wi-Fi and creates the "PicoConsole" network at 192.168.AP_SUBNET.1

// how busy each channel is (1-13): every network heard adds more the stronger it is
static int chan_busy[14];

// called once per network heard during the scan
static int scan_result(void *env, const cyw43_ev_scan_result_t *r) {

    // a real channel
    if (r && r->channel >= 1 && r->channel <= 13) {

        // stronger signal (rssi nearer 0) = more interference; -95 dBm or weaker counts 1
        int w = r->rssi + 96;

        // at least 1
        if (w < 1) w = 1;

        // add it
        chan_busy[r->channel] += w;
    }

    // keep scanning
    return 0;
}

// listens to the air for a moment and returns the quietest of channels 1, 6 and 11
static int pick_channel(void) {

    // listening needs the station side for a moment
    cyw43_arch_enable_sta_mode();

    // start from nothing
    memset(chan_busy, 0, sizeof chan_busy);

    // default scan options (every channel)
    cyw43_wifi_scan_options_t opt = { 0 };

    // start the scan; if it can't start, keep the usual channel
    if (cyw43_wifi_scan(&cyw43_state, &opt, NULL, scan_result) != 0) { cyw43_arch_disable_sta_mode(); return WIFI_CHANNEL; }

    // wait for it to finish (a few seconds at most)
    absolute_time_t end = make_timeout_time_ms(8000);

    // wait
    while (cyw43_wifi_scan_active(&cyw43_state) && !time_reached(end)) sleep_ms(50);

    // done listening
    cyw43_arch_disable_sta_mode();

    // the three channels that don't overlap each other
    const int cand[3] = { 1, 6, 11 };

    // best so far
    int best = WIFI_CHANNEL, best_score = 1 << 30;

    // each candidate
    for (int k = 0; k < 3; k++) {

        // a channel also feels networks up to 4 channels away (less the further they are)
        int c = cand[k], score = 0;

        // nearby channels
        for (int d = -4; d <= 4; d++) if (c + d >= 1 && c + d <= 13) score += chan_busy[c + d] * (5 - abs(d)) / 5;

        // tell the serial monitor
        printf("# channel %d busy score %d\n", c, score);

        // quieter (ties keep the earlier, so channel 6 wins over 11 only when quieter)
        if (score < best_score) { best_score = score; best = c; }
    }

    // the winner
    return best;
}

// the channel actually in use
static int wifi_channel = WIFI_CHANNEL;

static bool wifi_start(void) {

    // start the Wi-Fi chip; non-zero means it failed
    if (cyw43_arch_init()) return false;

    // pick the quietest channel (the controllers find the network on any channel by its name)
    if (WIFI_AUTO_CHANNEL) wifi_channel = pick_channel();

    // choose the channel before the network starts
    cyw43_wifi_ap_set_channel(&cyw43_state, wifi_channel);

    // create the network with WPA2 security
    cyw43_arch_enable_ap_mode(WIFI_SSID, WIFI_PASS, CYW43_AUTH_WPA2_AES_PSK);

    // turn off the radio's power saving: it can hold packets back for up to ~200 ms (= lag)
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);

    // our address, mask and gateway
    ip4_addr_t ip, mask, gw;

    // 192.168.AP_SUBNET.1
    IP4_ADDR(&ip, 192, 168, AP_SUBNET, 1);

    // 255.255.255.0
    IP4_ADDR(&mask, 255, 255, 255, 0);

    // the gateway is ourselves
    IP4_ADDR(&gw, 192, 168, AP_SUBNET, 1);

    // take the lwIP lock before changing network settings
    cyw43_arch_lwip_begin();

    // give the access-point interface that address
    netif_set_addr(&cyw43_state.netif[CYW43_ITF_AP], &ip, &mask, &gw);

    // start the tiny DHCP server so the laptop and the controllers get addresses
    dhcpd_start();

    // start the web server
    web_start();

    // start listening for controllers
    ctl_start();

    // release the lock
    cyw43_arch_lwip_end();

    // tell the serial monitor how to connect
    printf("Wi-Fi '%s' (password '%s') on channel %d -> open http://192.168.%d.1\n", WIFI_SSID, WIFI_PASS, wifi_channel, AP_SUBNET);

    // success
    return true;
}


// tells the serial monitor whenever a device (laptop or controller) joins or leaves the console's Wi-Fi, with the time
static void ap_watch(uint64_t now) {

    // how many were joined at the last look
    static int last = -1;

    // the most the chip can list, at most 16
    int max = 16; cyw43_wifi_ap_get_max_stas(&cyw43_state, &max); if (max > 16 || max < 1) max = 16;

    // their MAC addresses (6 bytes each)
    uint8_t macs[16 * 6]; int n = max;

    // ask the Wi-Fi chip
    cyw43_wifi_ap_get_stas(&cyw43_state, &n, macs);

    // no change
    if (n == last) return;

    // print the change and who is joined now
    printf("# [%lu s] Wi-Fi devices joined: %d (was %d)\n", (unsigned long)(now / 1000000), n, last < 0 ? 0 : last);

    // each one
    for (int k = 0; k < n; k++) printf("#   %02x:%02x:%02x:%02x:%02x:%02x\n", macs[k * 6], macs[k * 6 + 1], macs[k * 6 + 2], macs[k * 6 + 3], macs[k * 6 + 4], macs[k * 6 + 5]);

    // remember
    last = n;
}


// ====================== MAIN ===================================


int main(void) {

    // start USB serial (debug messages only; the console talks to the TV over Wi-Fi)
    stdio_init_all();

    // new random numbers
    rng_seed();

    // the console's PAUSE button
    hub_btn_init();

    // start Wi-Fi: the network, DHCP, the web server and the controller link; stop here if it fails
    if (!wifi_start()) { printf("# Wi-Fi failed to start\n"); while (true) tight_loop_contents(); }

    // start on the home screen
    go_home();

    // next time the loop runs
    absolute_time_t next = get_absolute_time();

    // time of the next game step (µs)
    uint64_t next_step = time_us_64();

    // game steps so far
    uint32_t step = 0;

    // what the LED shows now
    bool led = false;

    // ====================== MAIN LOOP: 1000 times per second ===================================
    
    while (true) {

        // schedule the next loop 1 ms after the last one
        next = delayed_by_us(next, LOOP_US);

        // sleep until then
        sleep_until(next);

        // the Pico's clock now (µs)
        uint64_t now = time_us_64();

        // a page just connected: start its stream fresh with the current screen
        if (link_hello) { link_hello = false; outq_len = 0; send_hello(); }

        // the PAUSE button: opens / closes the pause menu
        pause_check(now);

        // a game step every 1/60 s (catching up if a loop ran late, at most 3 steps at once)
        for (int k = 0; k < 3 && now >= next_step; k++) { next_step += STEP_US; game_step(step++); }

        // fell far behind (e.g. while the page loaded): don't try to catch up
        if (now > next_step + 100000) next_step = now;

        // racing: keep streaming the track while there is room
        if (g_mode == MODE_KART && g_sub == KS_RACE) kart_stream();

        // send waiting messages to the page
        outq_flush();

        // once a second: who is joined to the Wi-Fi (for the serial monitor)
        static uint64_t next_watch = 0; if (now >= next_watch) { next_watch = now + 1000000; ap_watch(now); }

        // LED: on when a controller is connected, slow blink (1 s) while waiting for one
        bool any = ctls[0].on || ctls[1].on || ctls[2].on, want = any || (now / 500000) % 2;

        // changed
        if (want != led) {

            // flip it
            led = want;

            // the Pico 2 W's LED is on the Wi-Fi chip
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led);
        }
    }
}
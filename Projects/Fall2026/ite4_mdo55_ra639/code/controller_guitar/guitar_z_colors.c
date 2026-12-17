/* =======================================================================================
 * guitar_z_colors.c  - guitar / color controller, two games on one file 
 * ---------------------------------------------------------------------------------------
 * WHAT IT DOES
 *   1. Reads 5 colored buttons 1000 times a second and stamps every press and release with
 *      the Pico's microsecond clock, so timing is measured on the controller, not over Wi-Fi.
 * 
 *   2. GAME 1, GUITAR ZERO: the Pico makes a new random note chart for the chosen
 *      song (taps, chords, holds), streams it to the page, and judges every press against the
 *      chart with its own clock.
 * 
 *   3. GAME 2, COLOR RECALL: the Pico shows a color sequence, the player repeats
 *      it and every round adds one more color.
 * 
 *   4. Serves a full-screen game page at http://192.168.22.1 (own Wi-Fi "PicoStation"). The page
 *      keeps a copy of the Pico's clock so notes are drawn exactly when the Pico expects them.
 * ======================================================================================= */


// ====================== INCLUDES ===================================

// standard input/output: printf debug messages over USB serial
#include <stdio.h>

// string helpers: memset, memcpy, memmove, strncmp, strlen
#include <string.h>

// variable argument lists for the message builder
#include <stdarg.h>

// atoi for reading settings from the web page
#include <stdlib.h>

// pico basics: GPIO, sleep, timers
#include "pico/stdlib.h"

// hardware random numbers (seeds every new chart and color sequence)
#include "pico/rand.h"

// wi-fi chip driver (also drives the on-board LED)
#include "pico/cyw43_arch.h"

// lwIP UDP: used by the tiny DHCP server
#include "lwip/udp.h"

// lwIP TCP: used by the web server
#include "lwip/tcp.h"

// lwIP network interface: to set the access point's IP address
#include "lwip/netif.h"

// console link: this is the GUITAR controller 
// (the link keeps the on-board LED on as a power light)

// yellow button (GP17) sends BT_18: OK / item / quick attack
#define CTL_PIN_B18 17

// green button (GP18) sends BT_16: drift / heavy attack
#define CTL_PIN_B16 18

// white button (GP19) sends BT_17: shield / BACK
#define CTL_PIN_B17 19

// blue (GP15) and red (GP16) only play Guitar Zero / Color Recall
#define CTL_PIN_B15 -1

// (red is not sent to the console either)
#define CTL_PIN_B19 -1

// the thumbstick has no push switch (pause / quit is the PAUSE button on the console)
#define CTL_PIN_SW  -1

// thumbstick x on GP26 (ADC0)
#define CTL_PIN_X   26

// thumbstick y on GP27 (ADC1)
#define CTL_PIN_Y   27

// the console link itself (Wi-Fi, HELLO / PAD packets, the console's answers)
#include "controller_link.h"


// ====================== SETTINGS YOU MAY CHANGE ===================================

// wi-fi network name the Pico creates 
#define WIFI_SSID        "PicoStation"

// wi-fi password (WPA2 needs at least 8 characters)
#define WIFI_PASS        "picostation4760"

// third number of the Pico's address: 192.168.AP_SUBNET.1 (pick 2..254 unique per group)
#define AP_SUBNET        22

// wi-fi channel: 1, 6 or 11 are least crowded
#define WIFI_CHANNEL     11


// guitar zero: a press this close to a note (ms) is PERFECT
#define WIN_PERFECT_MS   45

// guitar zero: a press this close to a note (ms) is GREAT
#define WIN_GREAT_MS     90

// guitar zero: a press this close to a note (ms) still counts (GOOD); further away is a miss
#define WIN_GOOD_MS      135


// guitar zero: a hold may be let go this early (ms) and still count as held to the end
#define SUSTAIN_GRACE_MS 100


// guitar zero: time from picking a song to its first beat (ms), lets the chart reach the page
#define LEAD_IN_MS       1500


// color recall: time allowed for each press (ms)
#define MEM_TIMEOUT_MS   5000

// color recall: pause before each new sequence is shown (ms)
#define MEM_SHOW_DELAY_MS 700


// a button change is ignored for this long after the last one (ms): stops contact bounce
#define DEBOUNCE_MS      12

// largest timing offset the player may set (ms, either direction)
#define OFFSET_MAX_MS    250


// ====================== BUTTONS / PINS ======================================

// number of buttons on the controller
#define NUM_BTN          5

// gpio of each button, in lane order: blue, red, yellow, green, white (pins 20, 21, 22, 24, 25)
static const uint BTN_PIN[NUM_BTN] = { 15, 16, 17, 18, 19 };

// button names for the serial monitor
static const char *BTN_NAME[NUM_BTN] = { "BLUE", "RED", "YELLOW", "GREEN", "WHITE" };

// lane numbers by color
#define B_BLUE   0

// red lane
#define B_RED    1

// yellow lane
#define B_YELLOW 2

// green lane
#define B_GREEN  3

// white lane
#define B_WHITE  4


// ====================== TIMING =====================================

// main loop period: 1000 µs = 1000 times per second (1 ms button timing)
#define LOOP_US          1000

// send a live frame to the page every 40 loops (25 times per second)
#define LIVE_EVERY       40


// ====================== MODES (which game, and which screen inside it) ===================================

// menu: choose a game
#define MODE_MENU        0

// game 1: guitar zero
#define MODE_RUSH        1

// game 2: color recall
#define MODE_MEMORY      2


// timing check from the page's Settings: presses are only reported, nothing is judged
#define MODE_TAP         3


// guitar zero: choosing a song
#define RS_SELECT        0

// guitar zero: playing a song (the chart is streamed at the start)
#define RS_PLAY          1

// guitar zero: showing the results
#define RS_RESULTS       2


// color recall: waiting to start
#define MS_START         0

// color recall: the page is showing the sequence
#define MS_SHOW          1

// color recall: the player repeats the sequence
#define MS_INPUT         2

// color recall: short pause after a correct round
#define MS_PAUSE         3

// color recall: game over
#define MS_OVER          4


// ====================== GLOBAL STATE ===================================

// which game (or the menu) is active
static int g_mode = MODE_MENU;

// the console's PAUSE menu is open (or its 3-2-1 countdown is running): the game is frozen
static bool g_frozen = false;

// when the freeze started (µs)
static uint64_t frozen_at = 0;


// which screen inside the active game
static int g_sub = 0;


// buttons held right now after debouncing (bit k = lane k)
static uint8_t btn_down = 0;

// time (µs) before which each button may not change again (debounce)
static uint64_t btn_lock[NUM_BTN];

// timing offset (ms): positive if the player's presses land late (screen/sound delay)
static volatile int g_offset_ms = 0;


// set by the web server when a new page connects (handled in the main loop)
static volatile bool sse_new = false;

// state of the random number generator used for charts and sequences
static uint32_t rng_s = 1;


// ====================== RANDOM NUMBERS ===================================

// seeds the generator from the hardware random source (a new chart every time)
static void rng_seed(void) {
    // never let the state be zero (xorshift would get stuck)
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

// random whole number from 0 to n-1
static int rnd(int n) {
    // take the remainder
    return (int)(rng_next() % (uint32_t)n);
}

// random number from 0.0 to just under 1.0
static float rndf(void) {
    // use the top 24 bits
    return (float)(rng_next() >> 8) / 16777216.0f;
}

// counts the 1 bits in a lane mask (= how many buttons)
static int bit_count(int m) {
    // bits found
    int c = 0;
    // look at the 5 lanes
    for (int k = 0; k < NUM_BTN; k++) if (m & (1 << k)) c++;
    // done
    return c;
}


// ====================== MESSAGE OUTBOX (events waiting to be sent to the page) ===================================

// the browser connection that receives live events (one viewer at a time)
static struct tcp_pcb *sse_pcb = NULL;

// size of the outbox: events wait here until lwIP has room to send them
#define OUTQ_SIZE        4096

// the waiting text
static char outq[OUTQ_SIZE];

// how many characters are waiting
static int outq_len = 0;

// adds raw, ready-made text to the outbox; false if it does not fit
static bool q_raw(const char *s, int n) {

    // no viewer: nothing to queue (the page gets a fresh start when it connects)
    if (sse_pcb == NULL) return false;

    // no room: drop it
    if (outq_len + n > OUTQ_SIZE) return false;

    // copy it in
    memcpy(outq + outq_len, s, n);

    // count it
    outq_len += n;

    // done
    return true;
}

// builds "event: NAME\ndata: {...}\n\n" from a printf-style format and queues it
static bool q_event(const char *name, const char *fmt, ...) {

    // room for one message
    char buf[700];

    // event name line and the start of the data line
    int n = snprintf(buf, sizeof buf, "event: %s\ndata: {", name);

    // the list of extra arguments
    va_list ap;

    // start reading them
    va_start(ap, fmt);

    // the JSON fields
    n += vsnprintf(buf + n, sizeof buf - n, fmt, ap);

    // done reading them
    va_end(ap);

    // message too long for the buffer: drop it
    if (n > (int)sizeof buf - 5) return false;

    // close the JSON and end the message with a blank line
    n += snprintf(buf + n, sizeof buf - n, "}\n\n");

    // queue it
    return q_raw(buf, n);
}

// sends as much of the outbox as lwIP has room for (called every loop)
static void outq_flush(void) {

    // take the lwIP lock before touching the connection
    cyw43_arch_lwip_begin();

    // viewer gone: throw the outbox away
    if (sse_pcb == NULL) outq_len = 0;

    // something waiting and a viewer to send it to
    if (sse_pcb != NULL && outq_len > 0) {

        // bytes to send now
        int n = outq_len;

        // no more than 1 KB at a time (lwIP's memory is small)
        if (n > 1024) n = 1024;

        // no more than lwIP has room for
        if (n > (int)tcp_sndbuf(sse_pcb)) n = tcp_sndbuf(sse_pcb);

        // send it (lwIP copies it) and remove it from the outbox
        if (n > 0 && tcp_write(sse_pcb, outq, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) {
            
            // slide the rest of the outbox to the front
            memmove(outq, outq + n, outq_len - n);

            // count it as sent
            outq_len -= n;

            // push it onto the network now
            tcp_output(sse_pcb);
        }
    }

    // release the lock
    cyw43_arch_lwip_end();
}

// sends one live frame (Pico time + buttons) if nothing else is waiting: "newest data wins"
static void live_push(void) {

    // take the lwIP lock
    cyw43_arch_lwip_begin();

    // only with a viewer, an empty outbox and a nearly empty send queue
    if (sse_pcb != NULL && outq_len == 0 && tcp_sndqueuelen(sse_pcb) < 2) {
        
        // one short message
        char msg[120];

        // the Pico's clock (µs) is read last, right before sending, so the page can sync to it
        int n = snprintf(msg, sizeof msg, "data: {\"t\":%llu,\"m\":%d,\"s\":%d,\"b\":%d,\"o\":%d}\n\n",
                         (unsigned long long)time_us_64(), g_mode, g_sub, btn_down, g_offset_ms);

        // send it
        if (tcp_write(sse_pcb, msg, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) tcp_output(sse_pcb);
    }

    // release the lock
    cyw43_arch_lwip_end();
}



// ====================== GAME 1: GUITAR ZERO (songs from MIDI files, judged on the Pico) ===================================

// the songs: songs.h, written by parse_midi.py from the MIDI files in midi/ (each note: start, length, pitch, which
// difficulties play it, and its fret with 4 or 5 frets). 

//   EASY    4 frets: press the fret when the note reaches the line
//   MEDIUM  same notes, but hold the fret and strum (thumbstick  up or down)
//   HARD    all 5 frets, more notes and two-fret chords, strum

//   song list: thumbstick  up/down = song, left/right = difficulty, any fret = play

#include "songs.h"

/* ---- tuning ---- */
#define GZ_GAME_NUMBER     2       // the console's number for Guitar Zero
#define GZ_STANDALONE      0       // 1 = play even if the console asks for another game (testing)

#define GZ_WIN_PERFECT     45      // ms either side of the note for each grade
#define GZ_WIN_GOOD        90
#define GZ_WIN_OK          140
#define GZ_HIT_OFFSET_MS   0       // + if hits are judged early, - if late

#define GZ_LEAD_IN_MS      3000    // countdown before the first note
#define GZ_OUTRO_MS        2500    // after the last note, before the results
#define GZ_DEBOUNCE_MS     12

#define GZ_STRUM_ON        60      // stick past this (out of 100) = a strum
#define GZ_STRUM_OFF       35      // must come back inside this before the next strum
#define GZ_MENU_ON         55
#define GZ_MENU_OFF        30
#define GZ_MENU_REPEAT_MS  280

#define GZ_LOOP_US         1000    // main loop: 1 ms
#define GZ_PUSH_MS         20      // live data to the page: 50 per second

/* ---- game state ---- */

enum { GZ_ST_WAIT, GZ_ST_MENU, GZ_ST_LOAD, GZ_ST_PLAY, GZ_ST_RESULTS };
enum { GZ_G_NONE, GZ_G_PERFECT, GZ_G_GOOD, GZ_G_OK, GZ_G_MISS, GZ_G_WRONG };

// frets from the thumbstick  outward: blue, red, yellow, green, white (same as BTN_PIN)
static const int GZ_FRET_PIN[5] = { 15, 16, 17, 18, 19 };          
static const char *const GZ_FRET_NAME[5] = { "blue", "red", "yellow", "green", "white" };

static volatile int gz_state = GZ_ST_WAIT;
static int gz_menu_song = 0, gz_menu_diff = EASY;      // menu cursor
static int gz_song_no = 0, gz_diff = EASY;             // what is being played
static volatile int gz_run = 0;                     // +1 each song start; the page reloads on change
static volatile int gz_page_ready_run = -1;         // the page has the notes for this run

static uint64_t gz_t_load, gz_t_results;
static uint64_t gz_t_zero;                          // when song time 0 ms happens (µs)
static uint64_t gz_t_paused;
static bool gz_paused = false;

static uint8_t gz_grade[MAX_SONG_LEN];              // per note, G_NONE until judged
static int gz_next_note = 0;                        // notes before this are all judged

static uint32_t gz_score = 0;
static int gz_streak = 0, gz_best_streak = 0, gz_wrong = 0;
static int gz_tally[4];                             // perfect, good, ok, miss
static uint32_t gz_best_score[NUM_SONGS][NUM_DIFFICULTIES];
static bool gz_new_best = false;

static bool gz_fret_held[5];
static uint64_t gz_fret_changed[5];
static int gz_stick_x, gz_stick_y;
static bool gz_strum_armed = true;
static int gz_strums = 0;                           // count, so the page can flash the line

static int gz_last_act = 0;

// the page reads the last few grades each frame; each has a sequence number so none are lost
typedef struct { uint16_t seq; int16_t note; uint8_t gz_grade, fret; } gz_hit_t;
#define GZ_HIT_LOG 16
static gz_hit_t gz_hit_log[GZ_HIT_LOG];
static uint16_t gz_hit_seq = 0;

static bool gz_page_connected(void);

/* ---- small helpers ---- */

static inline const song_t *gz_cur(void) { return &SONGS[gz_song_no]; }
static inline bool gz_is_hit_note(int i) { return (gz_cur()->notes[i].mask >> gz_diff) & 1; }
static inline int gz_fret_of(int i) { return DIFF_FRETS[gz_diff] == 4 ? gz_cur()->notes[i].fret4 : gz_cur()->notes[i].fret5; }
static inline int32_t gz_start_of(int i) { return (int32_t)gz_cur()->notes[i].start_ms; }

static int32_t gz_song_time(uint64_t now) {
    uint64_t t = gz_paused ? gz_t_paused : now;
    return (int32_t)(((int64_t)t - (int64_t)gz_t_zero) / 1000);
}

static int gz_multiplier(void) { return 1 + (gz_streak < 30 ? gz_streak : 30) / 10; }

static int gz_held_mask(void) {
    int m = 0;
    for (int f = 0; f < 5; f++) if (gz_fret_held[f]) m |= 1 << f;
    return m;
}

static void gz_log_hit(int note, int g, int fret) {
    if (++gz_hit_seq == 0) gz_hit_seq = 1;
    gz_hit_log[gz_hit_seq % GZ_HIT_LOG] = (gz_hit_t){ gz_hit_seq, (int16_t)note, (uint8_t)g, (uint8_t)fret };
}

// thumbstick , -100..100, + = right / up, held sideways like the other controllers
static void gz_read_stick(void) {
    int ax = ctl_axis(CTL_PIN_X - 26, ctl_cx), ay = -ctl_axis(CTL_PIN_Y - 26, ctl_cy);
#if CTL_STICK_TURNED
    gz_stick_x = ay; gz_stick_y = -ax;
#else
    gz_stick_x = ax; gz_stick_y = ay;
#endif
    if (CTL_INVERT_X) gz_stick_x = -gz_stick_x;
    if (CTL_INVERT_Y) gz_stick_y = -gz_stick_y;
}

/* ---- judging ---- */

static void gz_credit(int i, int g) {
    gz_grade[i] = (uint8_t)g;
    gz_tally[g - 1]++;
    gz_score += (g == GZ_G_PERFECT ? 100 : g == GZ_G_GOOD ? 70 : 40) * gz_multiplier();
    gz_log_hit(i, g, gz_fret_of(i));
}

static void gz_wrong_hit(int fret, int32_t t) {
    if (t < -200) return;                        // ignore the countdown
    gz_streak = 0; gz_wrong++;
    gz_log_hit(-1, GZ_G_WRONG, fret);
}

static int gz_grade_for(int32_t off) {
    off = abs(off);
    return off <= GZ_WIN_PERFECT ? GZ_G_PERFECT : off <= GZ_WIN_GOOD ? GZ_G_GOOD : GZ_G_OK;
}

// EASY: a fret press hits the closest waiting note on that fret
static void gz_press_hit(int fret, int32_t t) {
    int best = -1; int32_t best_off = GZ_WIN_OK + 1;
    for (int i = gz_next_note; i < gz_cur()->len && gz_start_of(i) <= t + GZ_WIN_OK; i++) {
        if (gz_grade[i] || !gz_is_hit_note(i) || gz_fret_of(i) != fret) continue;
        if (abs(t - gz_start_of(i)) < best_off) { best_off = abs(t - gz_start_of(i)); best = i; }
    }
    if (best < 0) { gz_wrong_hit(fret, t); return; }
    gz_credit(best, gz_grade_for(t - gz_start_of(best)));
    if (++gz_streak > gz_best_streak) gz_best_streak = gz_streak;
}

// MEDIUM / HARD: a strum hits the closest waiting note (or chord) if its frets are held
static void gz_strum_hit(int32_t t) {
    int32_t when = -1, best_off = GZ_WIN_OK + 1;
    for (int i = gz_next_note; i < gz_cur()->len && gz_start_of(i) <= t + GZ_WIN_OK; i++) {
        if (gz_grade[i] || !gz_is_hit_note(i)) continue;
        if (abs(t - gz_start_of(i)) < best_off) { best_off = abs(t - gz_start_of(i)); when = gz_start_of(i); }
    }
    if (when < 0) { gz_wrong_hit(9, t); return; }

    // frets that note/chord needs
    int need = 0;
    for (int i = gz_next_note; i < gz_cur()->len && gz_start_of(i) <= when; i++)
        if (gz_start_of(i) == when && !gz_grade[i] && gz_is_hit_note(i)) need |= 1 << gz_fret_of(i);
    if ((gz_held_mask() & need) != need) { gz_wrong_hit(9, t); return; }   // 9 = not a fret: the page shows it in the middle

    int g = gz_grade_for(t - when);
    for (int i = gz_next_note; i < gz_cur()->len && gz_start_of(i) <= when; i++)
        if (gz_start_of(i) == when && !gz_grade[i] && gz_is_hit_note(i)) gz_credit(i, g);
    if (++gz_streak > gz_best_streak) gz_best_streak = gz_streak;
}

/* ---- game flow ---- */

static void gz_go_menu(void) { gz_state = GZ_ST_MENU; gz_paused = false; }

static void gz_start_song(uint64_t now) {
    gz_song_no = gz_menu_song; gz_diff = gz_menu_diff;
    memset(gz_grade, 0, sizeof gz_grade);
    memset(gz_tally, 0, sizeof gz_tally);
    memset(gz_hit_log, 0, sizeof gz_hit_log);
    gz_next_note = 0; gz_score = 0; gz_streak = 0; gz_best_streak = 0; gz_wrong = 0;
    gz_paused = false; gz_run++; gz_t_load = now;
    gz_state = GZ_ST_LOAD;
    printf("# start '%s' on %s\n", gz_cur()->title, DIFF_NAME[gz_diff]);
}

static void gz_end_song(uint64_t now) {
    gz_new_best = gz_score > gz_best_score[gz_song_no][gz_diff];
    if (gz_new_best) gz_best_score[gz_song_no][gz_diff] = gz_score;
    gz_state = GZ_ST_RESULTS; gz_t_results = now;
    printf("# score %lu  perfect %d good %d ok %d miss %d\n", (unsigned long)gz_score, gz_tally[0], gz_tally[1], gz_tally[2], gz_tally[3]);
}

static void gz_update_game(uint64_t now) {

    bool ours = GZ_STANDALONE || ctl_game() == GZ_GAME_NUMBER;

    // the console's pause menu asked for the song list
    if (ctl_act_no != gz_last_act) { gz_last_act = ctl_act_no; if (gz_state != GZ_ST_WAIT) gz_go_menu(); }

    switch (gz_state) {
    case GZ_ST_WAIT:
        if (ours) gz_go_menu();
        return;

    case GZ_ST_MENU:
    case GZ_ST_RESULTS:
        if (!ours) gz_state = GZ_ST_WAIT;
        return;

    case GZ_ST_LOAD:
        // start once the page has the notes (or after 5 s, or if no page is open)
        if (gz_page_ready_run == gz_run || now - gz_t_load > 5000000u || !gz_page_connected()) {
            gz_t_zero = now + GZ_LEAD_IN_MS * 1000u;
            gz_state = GZ_ST_PLAY;
        }
        return;

    case GZ_ST_PLAY: {
        // freeze while the console's menu/countdown is up or it switched games
        bool want_pause = ctl_paused || !ours;
        if (want_pause && !gz_paused) { gz_paused = true; gz_t_paused = now; }
        if (!want_pause && gz_paused) { gz_t_zero += now - gz_t_paused; gz_paused = false; }
        if (gz_paused) return;

        int32_t t = gz_song_time(now);

        // notes that went by without being hit
        while (gz_next_note < gz_cur()->len && gz_start_of(gz_next_note) + GZ_WIN_OK < t) {
            if (!gz_grade[gz_next_note] && gz_is_hit_note(gz_next_note)) {
                gz_grade[gz_next_note] = GZ_G_MISS; gz_tally[3]++; gz_streak = 0;
                gz_log_hit(gz_next_note, GZ_G_MISS, gz_fret_of(gz_next_note));
            }
            gz_next_note++;
        }

        if (t > (int32_t)gz_cur()->length_ms + GZ_OUTRO_MS) gz_end_song(now);
        return;
    }
    }
}

/* ---- inputs ---- */

// true while the console's pause menu is up, and afterwards until every fret is let go and the stick is back in the middle
// (so the stick and buttons only move the pause menu, never the song list behind it)
static bool gz_menu_locked = false;

// updates the lock once per loop
static void gz_lock_update(void) {
    // console paused: lock the song list and results screen
    if (ctl_paused) { gz_menu_locked = true; return; }

    // not locked: nothing to do
    if (!gz_menu_locked) return;

    // any fret still held from using the pause menu?
    bool held = false;

    // check all five frets
    for (int f = 0; f < 5; f++) if (gz_fret_held[f]) held = true;

    // unlock once everything is let go and the stick is centred
    if (!held && abs(gz_stick_x) < GZ_MENU_OFF && abs(gz_stick_y) < GZ_MENU_OFF) gz_menu_locked = false;
}

// **song list ignores frets until this time (so the OK press from the console's check screen can't start a song)
static uint64_t gz_menu_ready = 0;

static void gz_on_fret(int f, uint64_t now) {
    printf("# fret %s (GP%d)\n", GZ_FRET_NAME[f], GZ_FRET_PIN[f]);
    if ((gz_state == GZ_ST_MENU || gz_state == GZ_ST_RESULTS) && gz_menu_locked) return;
    if (gz_state == GZ_ST_MENU) { if (now >= gz_menu_ready) gz_start_song(now); }
    else if (gz_state == GZ_ST_RESULTS && now - gz_t_results > 1500000u) gz_go_menu();
    else if (gz_state == GZ_ST_PLAY && !gz_paused && !DIFF_STRUM[gz_diff] && f < DIFF_FRETS[gz_diff])
        gz_press_hit(f, gz_song_time(now) - GZ_HIT_OFFSET_MS);
}

static void gz_on_strum(uint64_t now) {
    gz_strums++;
    if (gz_state == GZ_ST_PLAY && !gz_paused && DIFF_STRUM[gz_diff]) gz_strum_hit(gz_song_time(now) - GZ_HIT_OFFSET_MS);
}

// a change counts right away; the pin is then ignored for DEBOUNCE_MS
static void gz_poll_frets(uint64_t now) {
    for (int f = 0; f < 5; f++) {
        bool down = !gpio_get(GZ_FRET_PIN[f]);
        if (down == gz_fret_held[f] || now - gz_fret_changed[f] < GZ_DEBOUNCE_MS * 1000u) continue;
        gz_fret_held[f] = down; gz_fret_changed[f] = now;
        if (down) gz_on_fret(f, now);
    }
}

// strum = stick pushed up or down past STRUM_ON; it re-arms once it comes back
static void gz_poll_strum(uint64_t now) {
    if (gz_strum_armed && abs(gz_stick_y) > GZ_STRUM_ON) { gz_strum_armed = false; gz_on_strum(now); }
    else if (!gz_strum_armed && abs(gz_stick_y) < GZ_STRUM_OFF) gz_strum_armed = true;
}

// menu: up/down = song, left/right = difficulty; holding repeats
static void gz_poll_menu(uint64_t now) {
    static uint64_t moved_y, moved_x;
    if (gz_state != GZ_ST_MENU) return;

    // pause menu up (or its buttons not let go yet): the song list stays where it is
    if (gz_menu_locked) { moved_y = moved_x = 0; return; }

    if (abs(gz_stick_y) < GZ_MENU_OFF) moved_y = 0;
    else if (abs(gz_stick_y) > GZ_MENU_ON && (!moved_y || now - moved_y > GZ_MENU_REPEAT_MS * 1000u)) {
        gz_menu_song = (gz_menu_song + (gz_stick_y > 0 ? NUM_SONGS - 1 : 1)) % NUM_SONGS;
        moved_y = now;
    }
    if (abs(gz_stick_x) < GZ_MENU_OFF) moved_x = 0;
    else if (abs(gz_stick_x) > GZ_MENU_ON && (!moved_x || now - moved_x > GZ_MENU_REPEAT_MS * 1000u)) {
        gz_menu_diff += gz_stick_x > 0 ? 1 : -1;
        if (gz_menu_diff < 0) gz_menu_diff = 0;
        if (gz_menu_diff >= NUM_DIFFICULTIES) gz_menu_diff = NUM_DIFFICULTIES - 1;
        moved_x = now;
    }
}



// ====================== WEB PAGE (sent to the browser once; then it listens to /events) ===================================

// the whole page is one C string. Each line below is one line of HTML/CSS/JavaScript.
static const char GZ_PAGE[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Guitar Zero</title>"
    "<style>"
    "html,body{height:100%;margin:0}"
    "body{background:#121212;color:#e8e8e8;font:16px/1.4 Helvetica,Arial,sans-serif;overflow:hidden}"
    "canvas{position:fixed;inset:0;width:100%;height:100%;display:block}"
    ".screen{position:fixed;inset:0;display:none;background:#121212}"
    ".box{width:min(720px,92vw);margin:9vh auto 0}"
    "h1{font-size:28px;letter-spacing:.2em;margin:0 0 36px;font-weight:700}"
    ".label{font-size:12px;letter-spacing:.12em;color:#888;text-transform:uppercase;margin:0 0 8px}"
    "table{width:100%;border-collapse:collapse}"
    "td{padding:9px 10px;border-bottom:1px solid #2a2a2a}"
    "td.r{text-align:right;color:#999;font-variant-numeric:tabular-nums}"
    "tr.sel td{background:#e8e8e8;color:#121212}"
    "tr.sel td.r{color:#121212}"
    "#diffs{display:grid;grid-template-columns:repeat(3,1fr);border:1px solid #333;margin-top:28px}"
    "#diffs div{padding:10px 12px;border-right:1px solid #333}"
    "#diffs div:last-child{border-right:none}"
    "#diffs div.sel{background:#e8e8e8;color:#121212}"
    "#diffs b{display:block;font-size:15px}"
    "#diffs span{font-size:13px;opacity:.7}"
    ".foot{margin-top:28px;color:#888;font-size:14px;display:flex;justify-content:space-between;align-items:center}"
    "#frets{display:flex;gap:6px}"
    "#frets i{width:14px;height:14px;border:2px solid;opacity:.3}"
    "#frets i.on{opacity:1}"
    "#best{margin-top:14px;font-size:14px;color:#999;min-height:20px}"
    "#res .score{font-size:56px;font-weight:700;font-variant-numeric:tabular-nums;margin:6px 0 4px}"
    "#res .sub{color:#999;margin-bottom:28px}"
    "#sound{position:fixed;top:14px;left:50%;transform:translateX(-50%);background:#e8e8e8;color:#121212;border:none;font:inherit;font-size:14px;padding:7px 14px;cursor:pointer;display:none;z-index:5}"
    "#link{position:fixed;top:12px;right:14px;font-size:12px;color:#888;z-index:6}"
    "</style></head><body>"
    "<canvas id='c'></canvas>"
    "<div class='screen' id='wait'><div class='box'>"
    "<h1>GUITAR ZERO</h1>"
    "<p id='waitmsg' style='color:#999'>Waiting for the console.</p>"
    "</div></div>"
    "<div class='screen' id='menu'><div class='box'>"
    "<h1>GUITAR ZERO</h1>"
    "<p class='label'>Song</p><table id='list'></table>"
    "<div id='diffs'></div>"
    "<div id='best'></div>"
    "<div class='foot'><span>Stick up/down: song &nbsp; left/right: difficulty &nbsp; any fret: play</span><span id='frets'></span></div>"
    "</div></div>"
    "<div class='screen' id='load'><div class='box'>"
    "<h1>GUITAR ZERO</h1>"
    "<p id='loadmsg' style='color:#999'>Loading.</p>"
    "</div></div>"
    "<div class='screen' id='res'><div class='box'>"
    "<p class='label' id='restitle'></p>"
    "<div class='score' id='rscore'>0</div>"
    "<div class='sub' id='rsub'></div>"
    "<table id='rtab'></table>"
    "<div class='foot'><span>Any fret: back to the song list</span></div>"
    "</div></div>"
    "<button id='sound' onclick='audioOn()'>Click to turn on sound</button>"
    "<div id='link'>connecting</div>"
    "<script>"
    "const $ = id => document.getElementById(id);"

    // fret colors, from the thumbstick  outward
    "const FC = ['#2f6fdf', '#d8343f', '#e8b923', '#2fa84f', '#e8e8e8'];"
    "const WAIT = 0, MENU = 1, LOAD = 2, PLAY = 3, RES = 4;"
    "const GRADE = ['', 'Perfect', 'Good', 'OK', 'Miss', 'Miss'];"
    "const GRADE_COL = ['', '#e8e8e8', '#bbbbbb', '#999999', '#d8343f', '#d8343f'];"

    // how far ahead the highway shows
    "const AHEAD_MS = 1800;"

    // shift picture and sound if they feel late
    "const AV_MS = 0;"

    // from /songs
    "let songs = null;"

    // latest frame from the Pico
    "let F = { st: WAIT, j: [] };"

    // notes of the song being played
    "let chart = null;"
    "let loadingRun = -1, lastSeq = 0;"

    // song clock: song ms = performance.now() - clockOff
    "let clockOff = 0, synced = false, frozenT = 0;"
    "let flashAt = [0, 0, 0, 0, 0], strumAt = 0, lastStrums = 0, popups = [];"

    // ---------- songs and notes ----------
    "function loadSongs() {"
    "fetch('/gz/songs').then(r => r.json()).then(j => { songs = j; drawMenu(true); })"
    ".catch(() => setTimeout(loadSongs, 1500));"
    "}"
    "loadSongs();"
    "function loadChart(run, s) {"
    "loadingRun = run;"
    "fetch('/gz/chart?s=' + s).then(r => r.text()).then(text => {"
    "const lines = text.trim().split('\\n'), n = parseInt(lines[0].slice(2));"
    "if (lines.length - 1 !== n) throw 'incomplete';"
    "const c = { run, song: s, start: [], dur: [], pitch: [], mask: [], f4: [], f5: [], grade: new Uint8Array(n), voice: [] };"
    "for (let i = 1; i <= n; i++) {"
    "const v = lines[i].split(',').map(Number);"
    "c.start.push(v[0]); c.dur.push(v[1]); c.pitch.push(v[2]); c.mask.push(v[3]); c.f4.push(v[4]); c.f5.push(v[5]);"
    "}"
    "chart = c; nextSound = 0; lastSeq = 0;"
    "fetch('/gz/ready?r=' + run).catch(() => {});"
    "}).catch(() => { loadingRun = -1; });"
    "}"
    "const isHit = (i, d) => (chart.mask[i] >> d) & 1;"
    "const fretOf = (i, d) => songs.df[d] === 4 ? chart.f4[i] : chart.f5[i];"
    "const mmss = ms => { const s = Math.round(ms / 1000); return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0'); };"

    // ---------- sound ----------
    "let ac = null, out = null, nextSound = 0, audioMap = null;"
    "function audioOn() {"
    "try {"
    "if (!ac) {"
    "ac = new (window.AudioContext || window.webkitAudioContext)();"
    "out = ac.createGain(); out.gain.value = 0.5;"
    "const comp = ac.createDynamicsCompressor(); out.connect(comp); comp.connect(ac.destination);"
    "}"
    "ac.resume();"
    "} catch (e) {}"
    "setTimeout(() => { $('sound').style.display = (!ac || ac.state !== 'running') ? 'block' : 'none'; }, 200);"
    "}"
    "['pointerdown', 'keydown'].forEach(e => addEventListener(e, audioOn));"
    "audioOn();"

    // square wave for the tune, triangle for the bass
    "function playNote(i, when) {"
    "const p = chart.pitch[i], bass = p < 52, len = Math.max(0.06, chart.dur[i] / 1000);"
    "const osc = ac.createOscillator(), g = ac.createGain(), lp = ac.createBiquadFilter();"
    "osc.type = bass ? 'triangle' : 'square';"
    "osc.frequency.value = 440 * Math.pow(2, (p - 69) / 12);"
    "lp.type = 'lowpass'; lp.frequency.value = bass ? 1200 : 2400;"
    "const v = bass ? 0.3 : 0.1;"
    "g.gain.setValueAtTime(0, when);"
    "g.gain.linearRampToValueAtTime(v, when + 0.008);"
    "g.gain.linearRampToValueAtTime(v * 0.6, when + 0.12);"
    "g.gain.setValueAtTime(v * 0.6, when + len);"
    "g.gain.linearRampToValueAtTime(0, when + len + 0.05);"
    "osc.connect(lp); lp.connect(g); g.connect(out);"
    "osc.start(when); osc.stop(when + len + 0.06);"
    "chart.voice[i] = { g, end: when + len };"
    "}"
    "function thud() {"
    "if (!ac || ac.state !== 'running') return;"
    "const t = ac.currentTime, osc = ac.createOscillator(), g = ac.createGain();"
    "osc.type = 'sawtooth';"
    "osc.frequency.setValueAtTime(110, t); osc.frequency.exponentialRampToValueAtTime(50, t + 0.12);"
    "g.gain.setValueAtTime(0.15, t); g.gain.exponentialRampToValueAtTime(0.001, t + 0.14);"
    "osc.connect(g); g.connect(out); osc.start(t); osc.stop(t + 0.15);"
    "}"

    // cut a missed note short
    "function silence(i) {"
    "const v = chart && chart.voice[i];"
    "if (!v || !ac) return;"
    "const t = ac.currentTime;"
    "if (v.end > t) { v.g.gain.cancelScheduledValues(t); v.g.gain.setValueAtTime(v.g.gain.value, t); v.g.gain.linearRampToValueAtTime(0, t + 0.03); }"
    "}"
    "function silenceAll() { if (chart) { chart.voice.forEach((v, i) => v && silence(i)); chart.voice = []; } }"

    // schedule the notes of the next 300 ms
    "function scheduleSound(t) {"
    "if (!ac || ac.state !== 'running' || !chart) return;"
    "const target = ac.currentTime - (t + AV_MS) / 1000;"
    "if (audioMap === null || Math.abs(target - audioMap) > 0.08) audioMap = target;"
    "else audioMap += (target - audioMap) * 0.05;"
    "while (nextSound < chart.start.length && chart.start[nextSound] < t + 300) {"
    "const s = chart.start[nextSound];"
    "if (s >= t - 30 && chart.grade[nextSound] !== 4) playNote(nextSound, Math.max(ac.currentTime, audioMap + s / 1000));"
    "nextSound++;"
    "}"
    "}"
    "function seekSound(t) { nextSound = 0; if (chart) while (nextSound < chart.start.length && chart.start[nextSound] < t) nextSound++; }"

    // ---------- data from the Pico ----------
    "let arrivals = [];"
    "function onFrame(d) {"
    "const now = performance.now(), prev = F;"
    "F = d;"
    "arrivals.push(now); while (arrivals.length && arrivals[0] < now - 1000) arrivals.shift();"
    "if ((d.st === LOAD || d.st === PLAY) && songs && (!chart || chart.run !== d.r) && loadingRun !== d.r) loadChart(d.r, d.s);"

    // keep the least-delayed reading; drift slowly so the clock follows the Pico
    "if (d.st === PLAY && !d.pz) {"
    "const off = now - d.t;"
    "if (!synced || Math.abs((now - clockOff) - d.t) > 150) { clockOff = off; synced = true; }"
    "else clockOff = Math.min(clockOff + 0.05, off);"
    "} else { synced = false; frozenT = d.t; }"
    "if ((d.pz && !prev.pz) || (prev.st === PLAY && d.st !== PLAY)) silenceAll();"
    "if (!d.pz && prev.pz) seekSound(d.t + 300);"
    "if (d.sm !== lastStrums) { lastStrums = d.sm; strumAt = now; }"
    "if (chart && chart.run === d.r)"
    "for (const j of (d.j || []).slice().reverse())"
    "if (j[0] > lastSeq) { lastSeq = j[0]; onGrade(j); }"
    "if (d.st !== prev.st || d.st === MENU) drawMenu(d.st !== prev.st);"
    "showScreen();"
    "}"
    "function onGrade([seq, i, g, fret]) {"
    "const now = performance.now();"
    "if (i >= 0) chart.grade[i] = g;"
    "if (g <= 3) flashAt[fret] = now; else { thud(); if (i >= 0) silence(i); }"
    "popups.push({ fret, g, t: now });"
    "}"
    "let es = null, esOpened = 0, lastMsg = 0;"
    "function openStream() {"
    "if (es) es.close();"
    "esOpened = performance.now();"
    "es = new EventSource('/gz/events');"
    "es.onmessage = e => { lastMsg = performance.now(); onFrame(JSON.parse(e.data)); };"
    "}"
    "openStream();"
    "setInterval(() => {"
    "const now = performance.now();"
    "if (now - Math.max(lastMsg, esOpened) > 3000) openStream();"
    "$('link').textContent = now - lastMsg > 3000 ? 'disconnected' : arrivals.length < 35 ? 'weak link' : '';"
    "}, 1000);"

    // ---------- screens ----------
    "function showScreen() {"
    "const st = F.st;"
    "$('wait').style.display = st === WAIT ? 'block' : 'none';"
    "$('menu').style.display = st === MENU ? 'block' : 'none';"
    "$('load').style.display = st === LOAD ? 'block' : 'none';"
    "$('res').style.display = st === RES ? 'block' : 'none';"
    "if (st === WAIT) $('waitmsg').textContent = F.on ? 'Waiting for the console to start Guitar Zero (it is on game ' + F.g + ').' : 'Waiting for the console.';"
    "if (st === LOAD && songs) $('loadmsg').textContent = 'Loading ' + songs.s[F.s].t + '.';"
    "if (st === RES) drawResults();"
    "}"
    "let menuKey = '';"
    "function drawMenu(force) {"
    "if (!songs) return;"
    "const ms = F.ms || 0, md = F.md || 0, key = [ms, md, F.best].join();"
    "if (force || key !== menuKey) {"
    "menuKey = key;"
    "const N = songs.s.length, first = Math.max(0, Math.min(ms - 3, N - 7));"
    "let h = '';"
    "for (let i = first; i < Math.min(N, first + 7); i++)"
    "h += `<tr class='${i === ms ? 'sel' : ''}'><td>${songs.s[i].t}</td><td class='r'>${mmss(songs.s[i].ms)}</td></tr>`;"
    "$('list').innerHTML = h;"
    "$('diffs').innerHTML = songs.dn.map((name, d) =>"
    "`<div class='${d === md ? 'sel' : ''}'><b>${name[0] + name.slice(1).toLowerCase()}</b><span>${songs.df[d]} frets${songs.ds[d] ? ', strum' : ''} · ${songs.s[ms].n[d]} notes</span></div>`).join('');"
    "$('best').textContent = F.best ? 'Best score ' + F.best.toLocaleString() : '';"
    "}"
    "const fr = $('frets');"
    "if (!fr.children.length) fr.innerHTML = FC.map(c => `<i style='border-color:${c};background:${c}'></i>`).join('');"
    "[...fr.children].forEach((e, k) => e.classList.toggle('on', !!(F.h >> k & 1)));"
    "}"
    "function drawResults() {"
    "if (!songs) return;"
    "const n = songs.s[F.s].n[F.d] || 1, c = F.c, hit = c[0] + c[1] + c[2];"
    "$('restitle').textContent = songs.s[F.s].t + ' · ' + songs.dn[F.d].toLowerCase();"
    "$('rscore').textContent = F.sc.toLocaleString();"
    "$('rsub').textContent = (F.nb ? 'New best. ' : 'Best ' + F.best.toLocaleString() + '. ') + Math.round(hit / n * 100) + '% of notes hit.';"
    "$('rtab').innerHTML = [['Perfect', c[0]], ['Good', c[1]], ['OK', c[2]], ['Missed', c[3]], ['Wrong presses', F.w], ['Longest streak', F.bst]]"
    ".map(r => `<tr><td>${r[0]}</td><td class='r'>${r[1]}</td></tr>`).join('');"
    "}"

    // ---------- the highway ----------
    "const cv = $('c'), g = cv.getContext('2d');"
    "function fit() {"
    "const r = devicePixelRatio || 1, w = Math.round(cv.clientWidth * r), h = Math.round(cv.clientHeight * r);"
    "if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; }"
    "g.setTransform(r, 0, 0, r, 0, 0);"
    "return [cv.clientWidth, cv.clientHeight];"
    "}"
    "const songNow = () => (F.pz || !synced) ? frozenT : performance.now() - clockOff;"
    "function frame() {"
    "requestAnimationFrame(frame);"
    "if (F.st !== PLAY || !chart || !songs || chart.run !== F.r) return;"
    "const [W, H] = fit(), d = F.d, nf = songs.df[d], now = performance.now();"
    "const t = songNow() + AV_MS;"
    "if (!F.pz) scheduleSound(songNow());"

    // layout: a mild perspective, z = 0 at the hit line, 1 at the far end
    "const hitY = H * 0.85, farY = H * 0.1, width = Math.min(W * 0.55, H * 0.85), mid = W / 2, k = 1.8, sFar = 1 / (1 + k);"
    "const sc = z => 1 / (1 + k * z);"
    "const Y = z => farY + (hitY - farY) * (sc(z) - sFar) / (1 - sFar);"
    "const X = (u, z) => mid + u * width * sc(z);"
    "const laneX = (f, z) => X((f + 0.5) / nf - 0.5, z);"
    "g.fillStyle = '#121212'; g.fillRect(0, 0, W, H);"

    // board
    "g.fillStyle = '#1b1b1b';"
    "g.beginPath(); g.moveTo(X(-0.5, 1), Y(1)); g.lineTo(X(0.5, 1), Y(1)); g.lineTo(X(0.5, -0.06), Y(-0.06)); g.lineTo(X(-0.5, -0.06), Y(-0.06)); g.fill();"
    "g.strokeStyle = '#2c2c2c'; g.lineWidth = 1;"
    "for (let f = 0; f <= nf; f++) { const u = f / nf - 0.5; g.beginPath(); g.moveTo(X(u, 1), Y(1)); g.lineTo(X(u, -0.06), Y(-0.06)); g.stroke(); }"
    "for (let m = Math.ceil(t / 500) * 500; m < t + AHEAD_MS; m += 500) {"
    "const z = (m - t) / AHEAD_MS; g.strokeStyle = m % 2000 === 0 ? '#333' : '#242424';"
    "g.beginPath(); g.moveTo(X(-0.5, z), Y(z)); g.lineTo(X(0.5, z), Y(z)); g.stroke();"
    "}"

    // hit line (brightens on a strum)
    "const sf = Math.max(0, 1 - (now - strumAt) / 150);"
    "g.strokeStyle = sf > 0 ? `rgba(232,232,232,${0.4 + 0.6 * sf})` : '#555'; g.lineWidth = 2 + 3 * sf;"
    "g.beginPath(); g.moveTo(X(-0.5, 0), Y(0)); g.lineTo(X(0.5, 0), Y(0)); g.stroke();"

    // targets: filled while the fret is held
    "const R = width / nf * 0.3;"
    "for (let f = 0; f < nf; f++) {"
    "const x = laneX(f, 0), y = Y(0), held = F.h >> f & 1, fl = Math.max(0, 1 - (now - flashAt[f]) / 200);"
    "g.lineWidth = 3; g.strokeStyle = FC[f]; g.fillStyle = held ? FC[f] : '#1b1b1b';"
    "g.beginPath(); g.ellipse(x, y, R, R * 0.6, 0, 0, 7); g.fill(); g.stroke();"
    "if (fl > 0) { g.strokeStyle = `rgba(232,232,232,${fl})`; g.lineWidth = 2; g.beginPath(); g.ellipse(x, y, R * (1.15 + 0.3 * (1 - fl)), R * 0.6 * (1.15 + 0.3 * (1 - fl)), 0, 0, 7); g.stroke(); }"
    "}"

    // notes, far to near
    "let lo = 0, hi = chart.start.length;"
    "while (lo < hi) { const m = (lo + hi) >> 1; if (chart.start[m] < t - 300) lo = m + 1; else hi = m; }"
    "const list = [];"
    "for (let i = lo; i < chart.start.length && chart.start[i] < t + AHEAD_MS; i++) if (isHit(i, d)) list.push(i);"
    "for (let n = list.length - 1; n >= 0; n--) {"
    "const i = list[n], gr = chart.grade[i];"

    // hit notes disappear
    "if (gr && gr < 4) continue;"
    "const dt = chart.start[i] - t; if (dt < -0.06 * AHEAD_MS) continue;"
    "const z = dt / AHEAD_MS, s = sc(z), f = fretOf(i, d), x = laneX(f, z), y = Y(z), r = R * s;"
    "g.globalAlpha = gr === 4 ? 0.3 : Math.min(1, (1 - z) * 5);"
    "g.fillStyle = gr === 4 ? '#555' : FC[f];"
    "g.beginPath(); g.ellipse(x, y, r, r * 0.6, 0, 0, 7); g.fill();"
    "g.lineWidth = 2 * s; g.strokeStyle = '#121212'; g.stroke();"
    "g.globalAlpha = 1;"
    "}"

    // grade words above the frets
    "popups = popups.filter(p => now - p.t < 500);"
    "g.textAlign = 'center'; g.font = '600 ' + Math.round(width / nf * 0.17) + 'px Helvetica,Arial,sans-serif';"
    "for (const p of popups) {"
    "const a = 1 - (now - p.t) / 500, x = p.fret < nf ? laneX(p.fret, 0) : mid;"
    "g.globalAlpha = a; g.fillStyle = GRADE_COL[p.g];"
    "g.fillText(GRADE[p.g], x, Y(0) - R - 14 - (1 - a) * 24);"
    "g.globalAlpha = 1;"
    "}"
    "drawHud(W, H, t, X, Y, nf);"
    "}"
    "function drawHud(W, H, t, X, Y, nf) {"
    "const song = songs.s[F.s];"
    "g.fillStyle = '#2a2a2a'; g.fillRect(0, 0, W, 3);"
    "g.fillStyle = '#e8e8e8'; g.fillRect(0, 0, W * Math.max(0, Math.min(1, t / song.ms)), 3);"
    "g.textAlign = 'left'; g.fillStyle = '#e8e8e8'; g.font = '600 18px Helvetica,Arial,sans-serif';"
    "g.fillText(song.t, 24, 38);"
    "g.fillStyle = '#888'; g.font = '14px Helvetica,Arial,sans-serif';"
    "g.fillText(songs.dn[F.d].toLowerCase() + (songs.ds[F.d] ? ', hold the fret and strum' : '') + (F.pl ? ' · player ' + F.pl : ''), 24, 60);"
    "g.textAlign = 'right'; g.fillStyle = '#e8e8e8'; g.font = '700 34px Helvetica,Arial,sans-serif';"
    "g.fillText(F.sc.toLocaleString(), W - 24, 50);"
    "g.fillStyle = '#888'; g.font = '14px Helvetica,Arial,sans-serif';"
    "g.fillText('streak ' + F.stk + '   ×' + F.mx, W - 24, 72);"
    "if (t < 0 && !F.pz) { g.textAlign = 'center'; g.fillStyle = '#e8e8e8'; g.font = '700 120px Helvetica,Arial,sans-serif'; g.fillText(Math.ceil(-t / 1000), W / 2, H * 0.45); }"
    "if (F.pz) {"
    "g.fillStyle = 'rgba(18,18,18,.75)'; g.fillRect(0, 0, W, H);"
    "g.textAlign = 'center'; g.fillStyle = '#e8e8e8'; g.font = '700 40px Helvetica,Arial,sans-serif'; g.fillText('Paused', W / 2, H * 0.45);"
    "}"
    "}"
    "requestAnimationFrame(frame);"
    "showScreen();"
    "</script></body></html>";



// ====================== WEB SERVER (HTTP on port 80) ===================================

// same structure as bowling: the page, a live event stream, and a few small requests
//   /           the page
//   /events     live data, 50 per second
//   /songs      song list (JSON)
//   /chart?s=N  every note of song N, one per line: start,dur,pitch,mask,fret4,fret5
//   /ready?r=N  the page has the notes for run N, so the countdown can start

// the browser connection that receives live events
static struct tcp_pcb *gz_sse_pcb = NULL;

static bool gz_page_connected(void) { return gz_sse_pcb != NULL; }

// replies are sent in pieces this big (lwIP's memory is smaller than the page)
#define GZ_PAGE_CHUNK 1024

// how many replies can be in progress at once
#define GZ_PAGE_SLOTS 4

// one reply in progress: fixed text (data/len), or a song's notes (song >= 0, line = next line)
typedef struct { struct tcp_pcb *pcb; const char *data; uint32_t len, sent; int song; uint32_t line; } gz_page_job_t;

// table of replies in progress (pcb == NULL means the slot is free)
static gz_page_job_t gz_page_jobs[GZ_PAGE_SLOTS];

// the song list, built once at start
static char gz_songs_json[64 + NUM_SONGS * 120];
static int gz_songs_json_len;

// true if 'arg' points at one of the page_jobs slots
static bool gz_is_page_job(void *arg) {
    return arg >= (void *)&gz_page_jobs[0] && arg < (void *)&gz_page_jobs[GZ_PAGE_SLOTS];
}

// everything is queued: close politely (lwIP finishes sending first) and free the slot
static void gz_page_done(gz_page_job_t *job) {
    tcp_arg(job->pcb, NULL);
    tcp_sent(job->pcb, NULL);
    tcp_poll(job->pcb, NULL, 0);
    tcp_close(job->pcb);
    job->pcb = NULL;
}

// sends the next pieces of a reply; closes the connection once everything is queued
static void gz_page_continue(gz_page_job_t *job) {

    // fixed text: the page or the song list
    if (job->song < 0) {
        while (job->sent < job->len) {

            // one chunk, no more than lwIP has room for right now
            uint32_t len = job->len - job->sent;
            if (len > GZ_PAGE_CHUNK) len = GZ_PAGE_CHUNK;
            if (len > tcp_sndbuf(job->pcb)) len = tcp_sndbuf(job->pcb);

            // no room: wait for the browser to confirm earlier pieces
            if (len == 0) break;

            // queue it (copied)
            if (tcp_write(job->pcb, job->data + job->sent, (u16_t)len, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
            job->sent += len;
        }
        tcp_output(job->pcb);
        if (job->sent >= job->len) gz_page_done(job);
        return;
    }

    // a song's notes, written line by line straight from flash (line 0 = "N <count>")
    const song_t *s = &SONGS[job->song];
    while (job->line <= s->len) {

        // room in lwIP's send buffer and queue
        uint32_t room = tcp_sndbuf(job->pcb);
        if (room < 128 || tcp_sndqueuelen(job->pcb) >= TCP_SND_QUEUELEN - 2) break;

        // fill a chunk with as many lines as fit
        char buf[GZ_PAGE_CHUNK];
        int n = 0, cap = room < sizeof buf ? (int)room : (int)sizeof buf;
        uint32_t first = job->line;
        while (job->line <= s->len && n < cap - 40) {
            if (job->line == 0) n += snprintf(buf + n, cap - n, "N %u\n", (unsigned)s->len);
            else {
                const note_t *t = &s->notes[job->line - 1];
                n += snprintf(buf + n, cap - n, "%lu,%u,%u,%u,%u,%u\n", (unsigned long)t->start_ms, t->dur_ms, t->pitch, t->mask, t->fret4, t->fret5);
            }
            job->line++;
        }

        // refused: try the same lines again later
        if (tcp_write(job->pcb, buf, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) { job->line = first; break; }
    }
    tcp_output(job->pcb);
    if (job->line > s->len) gz_page_done(job);
}

// called by lwIP when the browser confirms it received some of our data
static err_t gz_page_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {

    // there is room again: send the next pieces
    if (gz_is_page_job(arg)) gz_page_continue((gz_page_job_t *)arg);
    return ERR_OK;
}

// called by lwIP about twice a second as a backup in case a "sent" callback was missed
static err_t gz_page_poll(void *arg, struct tcp_pcb *pcb) {
    if (gz_is_page_job(arg)) gz_page_continue((gz_page_job_t *)arg);
    return ERR_OK;
}

// starts a longer reply: header now, body through a page_jobs slot
static void gz_page_start(struct tcp_pcb *pcb, const char *hdr, const char *data, uint32_t len, int song) {
    
    // the header (copied)
    tcp_write(pcb, hdr, (u16_t)strlen(hdr), TCP_WRITE_FLAG_COPY);

    // look for a free slot
    for (int i = 0; i < GZ_PAGE_SLOTS; i++) {
        if (gz_page_jobs[i].pcb != NULL) continue;

        // claim it; lwIP hands it back to us in the callbacks
        gz_page_jobs[i] = (gz_page_job_t){ pcb, data, len, 0, song, 0 };
        tcp_arg(pcb, &gz_page_jobs[i]);
        tcp_sent(pcb, gz_page_sent);
        tcp_poll(pcb, gz_page_poll, 1);

        // send the first pieces now; the callbacks send the rest
        gz_page_continue(&gz_page_jobs[i]);
        return;
    }

    // all slots busy (very unlikely): close, the browser can retry
    tcp_close(pcb);
}

// a short reply in one go, then close
static void gz_reply_short(struct tcp_pcb *pcb, const char *r) {
    tcp_write(pcb, r, (u16_t)strlen(r), TCP_WRITE_FLAG_COPY);
    tcp_close(pcb);
}

// the merged file's web server hands Guitar Zero's connections to these three:

// a Guitar Zero connection closed or broke; true if it was one of ours (lwIP already freed it on an error)
static bool gz_web_gone(void *arg, struct tcp_pcb *pcb) {
    // the live stream
    if (pcb != NULL && pcb == gz_sse_pcb) { gz_sse_pcb = NULL; return true; }

    // same, seen from the error callback (arg = the pcb)
    if (arg != NULL && arg == gz_sse_pcb) { gz_sse_pcb = NULL; return true; }

    // a reply in progress
    if (gz_is_page_job(arg)) { ((gz_page_job_t *)arg)->pcb = NULL; return true; }

    // not ours
    return false;
}

// more data on a connection Guitar Zero already answered (ignored)
static bool gz_web_busy(void *arg, struct tcp_pcb *pcb) {
    return gz_is_page_job(arg) || (pcb != NULL && pcb == gz_sse_pcb);
}

// a request for Guitar Zero: "/gz" (the page), "/gz/events", "/gz/songs", "/gz/chart?s=N", "/gz/ready?r=N"; false if not ours
static bool gz_web_request(struct tcp_pcb *pcb, const char *req) {
    // only paths that start with /gz
    if (strncmp(req, "GET /gz", 7) != 0) return false;

    // the live stream
    if (strncmp(req, "GET /gz/events", 14) == 0) {
        static const char hdr[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n";
        tcp_write(pcb, hdr, sizeof hdr - 1, 0);
        tcp_output(pcb);

        // one screen at a time: drop an older stream at once
        if (gz_sse_pcb && gz_sse_pcb != pcb) { tcp_arg(gz_sse_pcb, NULL); tcp_abort(gz_sse_pcb); }
        gz_sse_pcb = pcb;
        tcp_arg(pcb, pcb);
        return true;
    }

    // a song's notes
    if (strncmp(req, "GET /gz/chart?s=", 16) == 0) {
        int s = atoi(req + 16);
        if (s < 0 || s >= NUM_SONGS) gz_reply_short(pcb, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        else gz_page_start(pcb, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", NULL, 0, s);
        return true;
    }

    // the page has the notes
    if (strncmp(req, "GET /gz/ready?r=", 16) == 0) {
        gz_page_ready_run = atoi(req + 16);
        gz_reply_short(pcb, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
        return true;
    }

    // the song list
    if (strncmp(req, "GET /gz/songs", 13) == 0) {
        gz_page_start(pcb, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", gz_songs_json, (uint32_t)gz_songs_json_len, -1);
        return true;
    }

    // the page ("/gz" or "/gz/")
    if (strncmp(req, "GET /gz ", 8) == 0 || strncmp(req, "GET /gz/ ", 9) == 0) {
        static char hdr[128];
        snprintf(hdr, sizeof hdr, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-store\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)(sizeof GZ_PAGE - 1));
        gz_page_start(pcb, hdr, GZ_PAGE, sizeof GZ_PAGE - 1, -1);
        return true;
    }

    // anything else under /gz
    gz_reply_short(pcb, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    return true;
}

// the song list: difficulty names, frets and strum, then each song's title, length and notes per difficulty
static void gz_build_songs_json(void) {
    int n = snprintf(gz_songs_json, sizeof gz_songs_json, "{\"dn\":[");
    for (int d = 0; d < NUM_DIFFICULTIES; d++) n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "%s\"%s\"", d ? "," : "", DIFF_NAME[d]);
    n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "],\"df\":[");
    for (int d = 0; d < NUM_DIFFICULTIES; d++) n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "%s%d", d ? "," : "", DIFF_FRETS[d]);
    n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "],\"ds\":[");
    for (int d = 0; d < NUM_DIFFICULTIES; d++) n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "%s%d", d ? "," : "", DIFF_STRUM[d] ? 1 : 0);
    n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "],\"s\":[");
    for (int i = 0; i < NUM_SONGS; i++) {
        n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "%s{\"t\":\"", i ? "," : "");
        for (const char *c = SONGS[i].title; *c && n < (int)sizeof gz_songs_json - 8; c++) {
            if (*c == '"' || *c == '\\') gz_songs_json[n++] = '\\';
            gz_songs_json[n++] = *c;
        }
        n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "\",\"ms\":%lu,\"n\":[", (unsigned long)SONGS[i].length_ms);
        for (int d = 0; d < NUM_DIFFICULTIES; d++) n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "%s%u", d ? "," : "", SONGS[i].count[d]);
        n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "]}");
    }
    n += snprintf(gz_songs_json + n, sizeof gz_songs_json - n, "]}");
    gz_songs_json_len = n < (int)sizeof gz_songs_json ? n : (int)sizeof gz_songs_json - 1;
}

// sends one JSON frame with the game's state to the open browser
static void gz_web_push(uint64_t now) {

    // nobody watching -> nothing to do
    if (gz_sse_pcb == NULL) return;

    // buffer for one "data: {...}\n\n" message
    char msg[600];

    // the frame
    int n = snprintf(msg, sizeof msg,
        "data: {\"st\":%d,\"g\":%d,\"on\":%d,\"pz\":%d,\"pl\":%d,\"t\":%ld,\"r\":%d,\"s\":%d,\"d\":%d,\"ms\":%d,\"md\":%d,"
        "\"sc\":%lu,\"stk\":%d,\"mx\":%d,\"bst\":%d,\"c\":[%d,%d,%d,%d],\"w\":%d,\"h\":%d,\"sm\":%d,\"best\":%lu,\"nb\":%d,\"j\":[",
        gz_state, ctl_game(), ctl_online() ? 1 : 0, gz_paused ? 1 : 0, ctl_player(), (long)(gz_state == GZ_ST_PLAY ? gz_song_time(now) : 0),
        gz_run, gz_song_no, gz_diff, gz_menu_song, gz_menu_diff,
        (unsigned long)gz_score, gz_streak, gz_multiplier(), gz_best_streak, gz_tally[0], gz_tally[1], gz_tally[2], gz_tally[3], gz_wrong, gz_held_mask(), gz_strums,
        (unsigned long)gz_best_score[gz_menu_song][gz_menu_diff], gz_new_best ? 1 : 0);

    // the last 8 grades (the page skips the ones it already has)
    for (int k = 0; k < 8; k++) {
        const gz_hit_t *h = &gz_hit_log[(uint16_t)(gz_hit_seq - k) % GZ_HIT_LOG];
        if (h->seq == 0 || h->seq != (uint16_t)(gz_hit_seq - k)) break;
        n += snprintf(msg + n, sizeof msg - n, "%s[%u,%d,%u,%u]", k ? "," : "", h->seq, h->note, h->gz_grade, h->fret);
    }
    n += snprintf(msg + n, sizeof msg - n, "]}\n\n");

    // lwIP must not be used by the network code at the same moment: take the lock
    cyw43_arch_lwip_begin();

    // "newest data wins": only send if at most 1 earlier frame is still waiting
    if (gz_sse_pcb && tcp_sndbuf(gz_sse_pcb) > n && tcp_sndqueuelen(gz_sse_pcb) < 2) {
        tcp_write(gz_sse_pcb, msg, n, TCP_WRITE_FLAG_COPY);
        tcp_output(gz_sse_pcb);
    }

    // release the lock
    cyw43_arch_lwip_end();
}



// ====================== GAME 2: COLOR RECALL (memory game) ===================================

// longest sequence the game keeps
#define MEM_MAX 100

// the color sequence (lanes 0-4)
static uint8_t mem_seq[MEM_MAX];

// colors in the sequence now
static int mem_len = 0;

// which color the player must press next
static int mem_idx = 0;

// Pico time (µs) the sequence starts being shown
static uint64_t mem_t0 = 0;

// how long each color lights up (ms), and the gap after it (ms)
static int mem_on_ms = 600, mem_gap_ms = 200;

// Pico time (µs) the showing ends
static uint64_t mem_show_end = 0;

// Pico time (µs) the next press must happen by
static uint64_t mem_deadline = 0;

// Pico time (µs) the pause after a round ends
static uint64_t mem_pause_until = 0;

// Pico time (µs) the game ended
static uint64_t mem_over_at = 0;

// best score since power-on (rounds completed)
static int mem_best = 0;

// the latest screen message, kept so a page that reconnects can show it again
static char mem_last[300];

// keeps a copy of the message and sends it
static void mem_send(const char *msg) {
    // keep a copy
    snprintf(mem_last, sizeof mem_last, "%s", msg);
    // send it
    q_raw(mem_last, strlen(mem_last));
}

// adds one random color (never 3 of the same in a row)
static void mem_add(void) {

    // pick a color
    int c = rnd(NUM_BTN);

    // the last two are the same as this one: pick a different color
    while (mem_len >= 2 && mem_seq[mem_len - 1] == c && mem_seq[mem_len - 2] == c) c = rnd(NUM_BTN);

    // add it
    if (mem_len < MEM_MAX) mem_seq[mem_len++] = (uint8_t)c;
}

// starts showing the whole sequence (gets faster as it gets longer)
static void mem_show(uint64_t now) {

    // light-up time: 600 ms, down to 280 ms
    mem_on_ms = 600 - 20 * (mem_len - 1);

    // never faster than this
    if (mem_on_ms < 280) mem_on_ms = 280;

    // gap: 200 ms, down to 110 ms
    mem_gap_ms = 200 - 6 * (mem_len - 1);

    // never shorter than this
    if (mem_gap_ms < 110) mem_gap_ms = 110;

    // start a moment from now
    mem_t0 = now + (uint64_t)MEM_SHOW_DELAY_MS * 1000u;

    // end of the show
    mem_show_end = mem_t0 + (uint64_t)mem_len * (uint64_t)(mem_on_ms + mem_gap_ms) * 1000u;

    // the sequence as text, e.g. "0241"
    char q[MEM_MAX + 1];

    // one digit per color
    for (int i = 0; i < mem_len; i++) q[i] = (char)('0' + mem_seq[i]);

    // end the text
    q[mem_len] = 0;

    // message for the page
    char msg[300];

    // sequence, start time, timings, level
    snprintf(msg, sizeof msg, "event: ms\ndata: {\"q\":\"%s\",\"t0\":%llu,\"on\":%d,\"gap\":%d,\"lv\":%d,\"best\":%d}\n\n",
             q, (unsigned long long)mem_t0, mem_on_ms, mem_gap_ms, mem_len, mem_best);

    // send it
    mem_send(msg);

    // showing
    g_sub = MS_SHOW;
}

// starts a new game: one color
static void mem_start(uint64_t now) {

    // new random sequence
    rng_seed();

    // empty
    mem_len = 0;

    // first color
    mem_add();

    // show it
    mem_show(now);

    // tell the serial monitor
    printf("COLOR RECALL: new game\n");
}

// ends the game: why = 1 wrong color, 2 too slow
static void mem_over(int why, int pressed, uint64_t now) {

    // rounds completed = the sequence length minus the one that failed
    int score = mem_len - 1;

    // a new best?
    bool nb = score > mem_best;

    // keep it
    if (nb) mem_best = score;

    // message for the page
    char msg[300];

    // why, what was pressed, what was expected, score, best
    snprintf(msg, sizeof msg, "event: mo\ndata: {\"why\":%d,\"l\":%d,\"x\":%d,\"sc\":%d,\"best\":%d,\"nb\":%d}\n\n",
             why, pressed, mem_seq[mem_idx], score, mem_best, nb ? 1 : 0);

    // send it
    mem_send(msg);

    // game over screen
    g_sub = MS_OVER;

    // remember when
    mem_over_at = now;

    // tell the serial monitor
    printf("COLOR RECALL over (%s): score %d\n", why == 1 ? "wrong color" : "too slow", score);
}

// runs every loop: end of showing, time limits, pause between rounds
static void mem_tick(uint64_t now) {

    // showing finished: the player's turn
    if (g_sub == MS_SHOW && now >= mem_show_end) {

        // start from the first color
        mem_idx = 0;

        // 5 s for the first press
        mem_deadline = now + (uint64_t)MEM_TIMEOUT_MS * 1000u;

        // message for the page
        char msg[200];

        // which color is next, and the deadline
        snprintf(msg, sizeof msg, "event: mi\ndata: {\"i\":0,\"n\":%d,\"dl\":%llu,\"lv\":%d,\"best\":%d}\n\n", mem_len, (unsigned long long)mem_deadline, mem_len, mem_best);

        // send it
        mem_send(msg);

        // input
        g_sub = MS_INPUT;
    }

    // waited too long for a press
    else if (g_sub == MS_INPUT && now > mem_deadline) mem_over(2, -1, now);

    // pause over: one more color, show the whole sequence again
    else if (g_sub == MS_PAUSE && now >= mem_pause_until) { mem_add(); mem_show(now); }
}

// a button changed while Color Recall is the active game
static void mem_button(int lane, bool down, uint64_t t) {

    // only presses matter
    if (!down) return;

    // start screen: any button starts
    if (g_sub == MS_START) {
        // start
        mem_start(t);

        // done
        return;
    }

    // game over: after 1.5 s, any button plays again
    if (g_sub == MS_OVER) {
        // too soon (a press meant for the sequence)
        if (t - mem_over_at < 1500000u) return;

        // play again
        mem_start(t);

        // done
        return;
    }

    // presses only count on the player's turn
    if (g_sub != MS_INPUT) return;

    // wrong color: game over
    if (lane != mem_seq[mem_idx]) { mem_over(1, lane, t); return; }

    // right color: next one
    mem_idx++;

    // the whole sequence repeated: round won
    if (mem_idx >= mem_len) {
        // short pause before the next round
        mem_pause_until = t + 900000u;

        // pause
        g_sub = MS_PAUSE;

        // message for the page
        char msg[160];

        // round number done
        snprintf(msg, sizeof msg, "event: mr\ndata: {\"lv\":%d,\"l\":%d}\n\n", mem_len, lane);

        // send it
        mem_send(msg);

        // done
        return;
    }

    // a new 5 s for the next press
    mem_deadline = t + (uint64_t)MEM_TIMEOUT_MS * 1000u;

    // tell the page which color was right and the new deadline
    q_event("mk", "\"i\":%d,\"l\":%d,\"n\":%d,\"dl\":%llu", mem_idx, lane, mem_len, (unsigned long long)mem_deadline);
}


// ====================== GAME SELECT  ======================================================

// switches to the menu or a game, resetting that game; the hub will call this too
static void select_game(int g) {

    // a new screen is never frozen
    g_frozen = false;

    // guitar zero starts on its song list; leaving it puts it back to waiting (an unfinished song is dropped)
    if (g == MODE_RUSH) { gz_go_menu(); gz_menu_ready = time_us_64() + 800000u; } else { gz_state = GZ_ST_WAIT; gz_paused = false; }
    
    // switch
    g_mode = g;

    // every game starts on its first screen
    g_sub = 0;

    // tell the page (with the best scores for the start screens)
    q_event("mode", "\"m\":%d,\"b\":\"0,0,0,0\",\"mb\":%d", g, mem_best);

    // tell the serial monitor
    printf("MODE -> %s\n", g == MODE_MENU ? "menu" : g == MODE_RUSH ? "Guitar Zero" : g == MODE_MEMORY ? "Color Recall" : "timing check");
}


// ====================== BUTTONS (polled 1000 times a second, every change time-stamped) ===================================

// sets up the 5 button pins as inputs with pull-ups (pressed = connected to GND = reads 0)
static void buttons_init(void) {

    // each button
    for (int k = 0; k < NUM_BTN; k++) {

        // claim the pin
        gpio_init(BTN_PIN[k]);

        // input
        gpio_set_dir(BTN_PIN[k], GPIO_IN);

        // pulled up: reads 1 until pressed
        gpio_pull_up(BTN_PIN[k]);
    }
}


// freezes or unfreezes the game to match the console; on unfreezing, every clock in the game moves on by the time spent frozen
static void freeze_check(uint64_t now) {

    // frozen while the console says paused, in a game
    bool want = ctl_paused && g_mode == MODE_MEMORY;

    // just paused: stop here
    if (want && !g_frozen) { g_frozen = true; frozen_at = now; q_event("fz", "\"f\":1"); printf("PAUSED by the console\n"); }

    // just resumed: carry on exactly where it stopped
    else if (!want && g_frozen) {

        // time spent frozen (µs)
        uint64_t d = now - frozen_at;

        // not frozen any more
        g_frozen = false;

        // color recall clocks: the sequence, the deadline, the pauses
        mem_t0 += d; mem_show_end += d; mem_deadline += d; mem_pause_until += d; mem_over_at += d;

        // the page moves its copies of those clocks by the same amount
        q_event("fz", "\"f\":0,\"d\":%llu", (unsigned long long)d);

        // tell the serial monitor
        printf("RESUMED by the console after %lu ms\n", (unsigned long)(d / 1000));
    }
}

// a debounced button change at time t (µs): report it, then let the active game use it
static void on_button(int lane, bool down, uint64_t t) {

    // every change goes to the page (lights the button on screen)
    q_event("b", "\"l\":%d,\"d\":%d,\"t\":%llu,\"bm\":%d", lane, down ? 1 : 0, (unsigned long long)t, btn_down);

    // frozen by the console's pause: the game ignores the buttons
    if (g_frozen) return;

    // menu: BLUE = game 1, RED = game 2
    if (g_mode == MODE_MENU) {
        // show presses on the serial monitor (handy for checking the wiring)
        if (down) printf("button %s\n", BTN_NAME[lane]);

        // a press of blue
        if (down && lane == B_BLUE) { select_game(MODE_RUSH); }

        // a press of red
        else if (down && lane == B_RED) { select_game(MODE_MEMORY); }

        // done
        return;
    }

    // game 1: guitar zero reads its frets itself (gz_poll_frets in the main loop)
    if (g_mode == MODE_RUSH) return;

    // game 2
    if (g_mode == MODE_MEMORY) { mem_button(lane, down, t); return; }

    // timing check: nothing to judge, the page does the maths from the "b" messages
}

// reads all 5 buttons once; a change counts at once, then that button is locked for DEBOUNCE_MS
static void buttons_poll(uint64_t now) {

    // each button
    for (int k = 0; k < NUM_BTN; k++) {
        // pressed right now? (0 on the pin = pressed)
        bool raw = !gpio_get(BTN_PIN[k]);

        // what we last accepted
        bool cur = (btn_down >> k) & 1;

        // no change, or still inside the bounce time: nothing to do
        if (raw == cur || now < btn_lock[k]) continue;

        // accept the change
        btn_down ^= (uint8_t)(1 << k);

        // ignore bounces for a short while
        btn_lock[k] = now + (uint64_t)DEBOUNCE_MS * 1000u;

        // the press/release time is the first sample that saw it (1 ms resolution)
        on_button(k, raw, now);
    }
}

// a page just connected: tell it everything it needs to draw the current screen
static void send_hello(void) {

    // mode, screen, offset, best scores
    q_event("mode", "\"m\":%d,\"b\":\"0,0,0,0\",\"mb\":%d", g_mode, mem_best);

    // frozen by the console's pause
    if (g_frozen) q_event("fz", "\"f\":1");

    // color recall in progress or over: the latest screen message
    if (g_mode == MODE_MEMORY && g_sub != MS_START) q_raw(mem_last, strlen(mem_last));
}



// ====================== TINY DHCP SERVER (gives the laptop an IP address on the Pico's network) ===================================

// dhcp server listens on UDP port 67
#define DHCP_SERVER_PORT 67

// dhcp clients listen on UDP port 68
#define DHCP_CLIENT_PORT 68

// up to 4 devices can get an address (laptop, phone, ...)
#define DHCP_MAX_CLIENTS 4

// first address handed out: 192.168.AP_SUBNET.16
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



// ====================== WEB PAGE (sent to the browser once; it then listens to /events) ===================================

// the whole page: HTML layout, CSS looks, JavaScript game screens (one line of the page per C string)
static const char PAGE[] =
    // tell the browser this is an HTML5 page
    "<!doctype html><html><head><meta charset='utf-8'>"

    // make it fit phones, laptops and projectors
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"

    // browser tab title, then start the styles
    "<title>PicoStation</title><style>"

    // color tokens for the dark theme, plus the five button colors
    ":root{--bg:#07080c;--pan:#11141b;--pan2:#171b24;--line:#272d3a;--tx:#e8ebf2;--mut:#8a92a6;--acc:#f2c94c;--c0:#3d8bff;--c1:#ff4d5e;--c2:#ffd23f;--c3:#3ddc84;--c4:#e9edf5}"

    // whole window, no scrolling: the game fills the screen
    "html,body{height:100%}body{margin:0;font:15px/1.45 system-ui,-apple-system,'Segoe UI',sans-serif;background:var(--bg);color:var(--tx);overflow:hidden;display:flex;flex-direction:column;user-select:none}"

    // buttons on the page (settings only: the game itself is played on the controller)
    "button{font:inherit;font-weight:600;border:1px solid #39404f;border-radius:6px;padding:6px 12px;background:#1d222d;color:var(--tx);cursor:pointer}button:hover{background:#272d3a}"

    // slim top bar
    "#top{display:flex;align-items:center;gap:14px;padding:8px 16px;background:#040508;border-bottom:1px solid var(--line);z-index:5}"

    // project name
    "#top h1{font-size:15px;margin:0;letter-spacing:.14em;font-weight:800}"

    // which screen is showing
    "#where{flex:1;color:var(--mut);font-size:14px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"

    // connection dot: amber = connecting, green = live, red = lost
    "#dot{width:10px;height:10px;border-radius:50%;background:#e0a030}"

    // the game area: everything below the top bar
    "#stage{flex:1;position:relative;min-height:0;overflow:hidden}"

    // the note highway canvas fills the game area
    "#cv{position:absolute;inset:0;width:100%;height:100%;display:block}"

    // every screen is a layer on top of the canvas; only one is shown
    ".scr{position:absolute;inset:0;display:none;flex-direction:column;align-items:center;justify-content:center;gap:18px;padding:20px;box-sizing:border-box}"

    // the visible screen
    ".scr.on{display:flex}"

    // big screen titles
    ".big{font-size:44px;font-weight:800;letter-spacing:.06em;margin:0;text-align:center}"

    // grey sub-titles
    ".sub{color:var(--mut);font-size:16px;text-align:center;margin:0}"

    // game cards on the menu
    ".cards{display:flex;gap:26px;flex-wrap:wrap;justify-content:center}"

    // one card
    ".card{width:330px;max-width:84vw;background:var(--pan);border:1px solid var(--line);border-radius:14px;padding:22px 24px;box-sizing:border-box;border-top:5px solid var(--cc)}"

    // card title and text
    ".card h2{margin:0 0 6px;font-size:24px;letter-spacing:.05em}.card p{margin:0 0 16px;color:#b8bfcf}"

    // the colored "press this button" label
    ".key{display:inline-flex;align-items:center;gap:8px;font-weight:700;font-size:14px;padding:6px 12px;border-radius:999px;background:#0b0d12;border:1px solid var(--line)}"

    // small colored circle inside the label
    ".kd{width:14px;height:14px;border-radius:50%;background:var(--cc);box-shadow:0 0 10px var(--cc)}"

    // the 5-button controller picture (lights up as buttons are pressed)
    ".pad{display:flex;gap:14px;align-items:center}"

    // one button of the controller picture
    ".pad span{width:34px;height:34px;border-radius:50%;border:3px solid var(--cc);background:#0b0d12;transition:background .05s,box-shadow .05s}"

    // a pressed button glows in its color
    ".pad span.dn{background:var(--cc);box-shadow:0 0 18px var(--cc)}"

    // song list rows
    ".songs{display:flex;flex-direction:column;gap:12px;width:min(640px,92vw)}"

    // one song row
    ".song{display:flex;align-items:center;gap:16px;background:var(--pan);border:1px solid var(--line);border-left:6px solid var(--cc);border-radius:10px;padding:12px 16px}"

    // song name and details
    ".song b{font-size:20px;display:block}.song i{font-style:normal;color:var(--mut);font-size:14px}"

    // best score on the right of a song row
    ".song .bs{margin-left:auto;text-align:right;font-size:13px;color:var(--mut)}.song .bs b{font-size:18px;color:var(--tx)}"

    // results panel
    ".res{background:var(--pan);border:1px solid var(--line);border-radius:14px;padding:24px 34px;min-width:min(520px,90vw);box-sizing:border-box;text-align:center}"

    // stars on the results
    ".stars{font-size:38px;letter-spacing:6px;color:var(--acc)}.stars i{color:#2e3442;font-style:normal}"

    // result numbers grid
    ".grid{display:grid;grid-template-columns:repeat(4,1fr);gap:10px;margin-top:14px}.grid div{background:var(--pan2);border-radius:8px;padding:8px}.grid b{display:block;font-size:22px}.grid span{font-size:12px;color:var(--mut);text-transform:uppercase;letter-spacing:.06em}"

    // "new best" badge
    ".nb{display:inline-block;background:var(--acc);color:#111;font-weight:800;border-radius:6px;padding:2px 10px;margin-left:8px;font-size:14px;vertical-align:middle}"

    // hint line at the bottom of screens
    ".hint{position:absolute;bottom:14px;left:0;right:0;text-align:center;color:var(--mut);font-size:14px}"

    // color recall: the row of 5 big pads
    ".mpads{display:flex;gap:min(3vw,28px);align-items:center;justify-content:center}"

    // one memory pad (dim until it lights)
    ".mp{width:min(15vw,150px);height:min(15vw,150px);border-radius:50%;background:var(--cc);opacity:.18;transition:opacity .06s,transform .06s,box-shadow .06s}"

    // a lit memory pad
    ".mp.lit{opacity:1;transform:scale(1.06);box-shadow:0 0 50px var(--cc)}"

    // level and status above the pads
    "#mlv{font-size:20px;color:var(--mut);letter-spacing:.12em;font-weight:700}#mst{font-size:40px;font-weight:800}"

    // progress dots: how much of the sequence is repeated
    "#mdots{display:flex;gap:6px;min-height:14px}#mdots i{width:12px;height:12px;border-radius:50%;background:#2a3040}#mdots i.ok{background:var(--good,#5ec27a)}"

    // 5-second timer bar
    "#mtimer{width:min(480px,80vw);height:8px;background:#1d222d;border-radius:4px;overflow:hidden}#mtimer div{height:100%;width:0;background:var(--acc)}"

    // game over card for color recall
    "#mover{display:none;background:var(--pan);border:1px solid var(--line);border-radius:14px;padding:18px 30px;text-align:center}"

    // timing check: the flashing beat circle
    "#tbeat{width:160px;height:160px;border-radius:50%;border:4px solid var(--acc);transition:background .05s}#tbeat.on{background:var(--acc)}"

    // click-to-enable-sound layer (browsers need one click before they may play sound)
    "#dot{box-shadow:0 0 8px currentColor}#dott{font-size:14px;font-weight:600;color:#e0a030;white-space:nowrap}#snd{position:absolute;left:50%;bottom:16px;transform:translateX(-50%);background:rgba(10,12,18,.9);border:1px solid var(--line);border-radius:10px;padding:8px 16px;display:none;z-index:20;cursor:pointer;font-size:14px;font-weight:600;color:#c9d0db}"

    // settings drawer, slides in from the right
    "#drawer{position:fixed;top:0;right:0;bottom:0;width:min(420px,94vw);background:#0e1117;border-left:1px solid var(--line);transform:translateX(102%);transition:transform .25s;z-index:30;padding:16px 20px;box-sizing:border-box;overflow-y:auto}"

    // drawer open
    "#drawer.open{transform:none;box-shadow:-20px 0 40px rgba(0,0,0,.5)}"

    // drawer rows
    "#drawer h3{margin:18px 0 6px;font-size:14px;color:#c3c9d6;text-transform:uppercase;letter-spacing:.06em}#drawer label{display:block;color:#c3c9d6;font-size:14px;margin:6px 0}#drawer input[type=range]{width:100%}"

    // small info text in the drawer
    ".inf{color:var(--mut);font-size:13px}"

    // narrow screens: smaller titles and cards
    "@media(max-width:700px){.big{font-size:30px}.card{padding:16px}.grid{grid-template-columns:repeat(2,1fr)}}"

    // end of styles; top bar: name, screen name, connection dot, settings and full screen
    "</style></head><body><div id='top'><h1 id='gname'>PICOSTATION</h1><span id='where'>Connecting</span><span id='dot' title='connection'></span><span id='dott'>Connection Status: Connecting</span><button onclick='drawer(1)'>Settings</button><button onclick='fullScr()'>Full Screen</button></div>"

    // the game area: the highway canvas, then one layer per screen
    "<div id='stage'><canvas id='cv'></canvas>"

    // menu screen: the two games and the controller check
    "<div class='scr' id='s_menu'><p class='big'>PICOSTATION</p><p class='sub'>Waiting for the console to start a game</p><div class='pad' id='pad_menu' style='display:none'></div></div>"

    // guitar zero: song select screen
    "<div class='scr' id='s_select'><p class='big'>GUITAR ZERO</p><p class='sub'>Pick a song with its button. Every play is a new note pattern.</p><div class='songs' id='songs'></div><div class='hint'>PAUSE button on the console: pause menu</div></div>"

    // guitar zero: playing (the canvas draws everything; this layer is empty)
    "<div class='scr' id='s_rush'></div>"

    // guitar zero: results screen
    "<div class='scr' id='s_results'><div class='res'><p class='sub' id='r_song'></p><p class='big' id='r_score'>0</p><div class='stars' id='r_stars'></div><div class='grid' id='r_grid'></div></div><div class='hint'>Any color: play again (new note pattern) · WHITE: song list</div></div>"

    // color recall screen: level, status, progress, timer, the 5 pads, game over card
    "<div class='scr' id='s_mem'><div id='mlv'>COLOR RECALL</div><div id='mst'>Press any color to start</div><div id='mdots'></div><div id='mtimer'><div id='mtbar'></div></div><div class='mpads' id='mpads'></div><div id='mover'></div><div class='hint' id='mhint'></div></div>"

    // timing check screen
    "<div class='scr' id='s_tap'><p class='big'>TIMING CHECK</p><p class='sub' id='t_msg'>Press any button exactly on each beat (with the sound and the flash)</p><div id='tbeat'></div><p class='sub' id='t_res'></p></div>"

    // click-to-enable-sound layer, then the end of the game area
    "<div id='snd' onclick='audioOn()'>Sound is blocked by the browser: click anywhere once to turn it on</div></div>"

    // settings drawer: timing offset, note speed, volume, link quality
    "<div id='drawer'><div style='display:flex;align-items:center'><b style='flex:1;font-size:16px'>Settings</b><button onclick='drawer(0)'>Close</button></div><div hidden><input type='range' id='off' min='-250' max='250' step='1' value='0'><b id='offv'></b><p id='tapinf'></p></div><h3>Note speed</h3><label>Notes visible for: <b id='lav'>1.5 s</b><input type='range' id='la' min='800' max='2600' step='50' value='1500'></label><h3>Sound</h3><label>Volume: <b id='volv'>70%</b><input type='range' id='vol' min='0' max='100' value='70'></label><p id='link' hidden></p></div>"

    // start of the script: a short name for getElementById, the button colors and names
    "<script>const $=id=>document.getElementById(id);const COL=['#3d8bff','#ff4d5e','#ffd23f','#3ddc84','#e9edf5'];const NM=['BLUE','RED','YELLOW','GREEN','WHITE'];"

    // note pitches for each lane (A minor pentatonic) and memory-game tones (C major pentatonic)
    "const PITCH=[220,261.63,293.66,329.63,392];const MTONE=[261.63,329.63,392,440,523.25];"

    // song list (same order as the Pico's SONGS table): name, tempo, difficulty name, lanes
    "const SONGS=[['Warm Up',92,'Easy',3],['Street Lights',112,'Medium',4],['Neon Run',128,'Hard',5],['Overdrive',150,'Expert',5]];"

    // game state: mode, buttons held, best scores, the song being played, memory game, current screen
    "let G={m:-1,s:0,bm:0,best:[0,0,0,0],mb:0},R=null,M=null,SCR='',LA=1500,VOL=0.7;"

    // read saved settings (note speed, volume) from this browser, if any
    "try{const v=JSON.parse(localStorage.getItem('ps_set')||'{}');if(v.la)LA=v.la;if(v.vol!==undefined)VOL=v.vol}catch(e){}"

    // saves the settings in this browser
    "function saveSet(){try{localStorage.setItem('ps_set',JSON.stringify({la:LA,vol:VOL}))}catch(e){}}"

    // opens (1) or closes (0) the settings drawer
    "function drawer(o){$('drawer').classList.toggle('open',!!o)}"

    // full screen on or off
    "function fullScr(){const d=document;if(d.fullscreenElement)d.exitFullscreen();else d.documentElement.requestFullscreen().catch(()=>{})}"

    // each live frame carries the Pico's time; (Pico time - arrival time) is largest for the least-delayed frames
    "let SYN=[],CLK=null,SPREAD=0;"

    // adds one sample and keeps the best (largest) one from the last 8 seconds
    "function syncAdd(tus){const a=performance.now(),d=tus/1000-a;SYN.push([a,d]);while(SYN.length&&a-SYN[0][0]>8000)SYN.shift();let mx=-1e18;for(const s of SYN)if(s[1]>mx)mx=s[1];CLK=mx;const ds=SYN.map(s=>s[1]).sort((x,y)=>x-y);SPREAD=mx-ds[Math.floor(ds.length/2)]}"

    // the Pico's clock right now, in milliseconds
    "let FZ=null;function pnow(){return FZ!==null?FZ:performance.now()+(CLK===null?0:CLK)}"

    // ---- sound (Web Audio, made from oscillators: no sound files) ----
    "let AC=null,MAS=null,NOISE=null;"

    // turns sound on (browsers only allow this after a click)
    "function linkSet(k){if(k===window._lk)return;window._lk=k;const c=k==='good'?'#3ddc84':k==='poor'?'#e0a030':'#ff4d5e';$('dot').style.background=c;$('dott').style.color=c;$('dott').textContent='Connection Status: '+(k==='good'?'Good':k==='poor'?'Poor':'Disconnected')}function audioOn(){if(AC){if(AC.state!=='running')AC.resume().then(()=>{$('snd').style.display='none'}).catch(()=>{});else $('snd').style.display='none';return}try{AC=new (window.AudioContext||window.webkitAudioContext)();MAS=AC.createGain();MAS.gain.value=VOL;MAS.connect(AC.destination);const n=AC.createBuffer(1,AC.sampleRate,AC.sampleRate),c=n.getChannelData(0);for(let i=0;i<c.length;i++)c[i]=Math.random()*2-1;NOISE=n}catch(e){AC=null}$('snd').style.display=AC&&AC.state==='running'?'none':'block';if(AC)AC.onstatechange=()=>{if(AC.state==='running')$('snd').style.display='none'}}"

    // a click or key anywhere also turns sound on
    "document.addEventListener('pointerdown',audioOn);document.addEventListener('keydown',e=>{audioOn();if(e.key==='Escape')drawer(0)});"

    // converts a Pico time (ms) to an audio-clock time (s), allowing for the speaker delay
    "function acAt(pms){return Math.max(AC.currentTime,AC.currentTime+(pms-pnow())/1000-(AC.outputLatency||0))}"

    // one tone: frequency, start, length, wave shape, loudness
    "function tone(f,t,len,type,vol){if(!AC)return;const o=AC.createOscillator(),g=AC.createGain();o.type=type;o.frequency.value=f;g.gain.setValueAtTime(0,t);g.gain.linearRampToValueAtTime(vol,t+0.005);g.gain.exponentialRampToValueAtTime(0.001,t+len);o.connect(g);g.connect(MAS);o.start(t);o.stop(t+len+0.02)}"

    // a burst of noise through a filter (snare, hi-hat, clicks)
    "function noise(t,len,freq,type,vol){if(!AC)return;const s=AC.createBufferSource(),f=AC.createBiquadFilter(),g=AC.createGain();s.buffer=NOISE;f.type=type;f.frequency.value=freq;g.gain.setValueAtTime(vol,t);g.gain.exponentialRampToValueAtTime(0.001,t+len);s.connect(f);f.connect(g);g.connect(MAS);s.start(t);s.stop(t+len+0.02)}"

    // kick drum: a fast falling sine
    "function kick(t){if(!AC)return;const o=AC.createOscillator(),g=AC.createGain();o.frequency.setValueAtTime(150,t);o.frequency.exponentialRampToValueAtTime(45,t+0.12);g.gain.setValueAtTime(0.9,t);g.gain.exponentialRampToValueAtTime(0.001,t+0.25);o.connect(g);g.connect(MAS);o.start(t);o.stop(t+0.3)}"

    // a plucked note for a hit (two detuned saws through a closing filter)
    "function pluck(f,t){if(!AC)return;const g=AC.createGain(),lp=AC.createBiquadFilter();lp.type='lowpass';lp.frequency.setValueAtTime(3200,t);lp.frequency.exponentialRampToValueAtTime(500,t+0.3);g.gain.setValueAtTime(0.0001,t);g.gain.linearRampToValueAtTime(0.22,t+0.006);g.gain.exponentialRampToValueAtTime(0.001,t+0.45);lp.connect(g);g.connect(MAS);[f,f*1.006].forEach(fr=>{const o=AC.createOscillator();o.type='sawtooth';o.frequency.value=fr*2;o.connect(lp);o.start(t);o.stop(t+0.5)})}"

    // shows one screen layer and names it in the top bar
    "function scr(id,title){if(SCR!==id){document.querySelectorAll('.scr').forEach(e=>e.classList.toggle('on',e.id==='s_'+id));SCR=id}$('where').textContent=title}"

    // draws the controller picture (5 circles) inside an element
    "function padHtml(id){$(id).innerHTML=COL.map((c,k)=>`<span style='--cc:${c}' title='${NM[k]}'></span>`).join('')}"

    // lights the controller picture to match the buttons held
    "function padShow(){document.querySelectorAll('.pad').forEach(p=>[...p.children].forEach((s,k)=>s.classList.toggle('dn',!!(G.bm&(1<<k)))))}"

    // fills the song list with each song's button color and best score
    "function showSelect(){$('songs').innerHTML=SONGS.map((s,k)=>`<div class='song' style='--cc:${COL[k]}'><span class='key'><span class='kd'></span>${NM[k]}</span><div><b>${s[0]}</b><i>${s[2]} · ${s[1]} BPM · ${s[3]} buttons</i></div><div class='bs'>best<b>${G.best[k]||'-'}</b></div></div>`).join('');scr('select','Guitar Zero · song select')}"

    // switches the page to a mode the Pico reports (0 menu, 1 guitar zero, 2 color recall, 3 timing check)
    "function setMode(m){G.m=m;$('gname').textContent=m===2?'COLOR RECALL':m===1?'GUITAR ZERO':'PICOSTATION';if(m===0){R=null;scr('menu','Waiting')}else if(m===1){R=null;showSelect()}else if(m===2){memReset();scr('mem','Color Recall')}else if(m===3){scr('tap','Timing check')}}"

    // ---- messages from the Pico ----
    "const H={};H.fz=d=>{if(d.f){if(FZ===null)FZ=pnow();return}FZ=null;const ms=(d.d||0)/1000;if(R)R.t0+=ms;if(M){M.t0+=ms;if(M.dl)M.dl+=ms;if(M.dlStart)M.dlStart+=ms}};"

    // mode change (also the first message after connecting): best scores, then the screen
    "H.mode=d=>{G.best=d.b.split(',').map(Number);G.mb=d.mb;setMode(d.m)};"

    // song list (guitar zero start screen)
    "H.sel=d=>{G.best=d.b.split(',').map(Number);if(G.m===1)showSelect()};"

    // a button changed on the controller: light it, and pass it to the active screen
    "H.b=d=>{G.bm=d.bm;padShow();if(d.d){if(G.m===2)memPress(d.l);if(G.m===3)tapPress(d.t/1000)}};"

    // a song starts: settings, beat 0 time, empty chart (filled by rc messages)
    "H.rs=d=>{R={sg:d.sg,nm:d.nm,bpm:d.bpm,ln:d.ln,lv:d.lv,t0:d.t0/1000,n:d.n,len:d.len,bars:d.bars,beat:60000/d.bpm,notes:[],sc:0,cb:0,mx:1,fx:[],jd:null,nextBeat:0};scr('rush','Guitar Zero · '+d.nm)};"

    // a piece of the chart: 't,lanes,hold;...' starting at note i
    "H.rc=d=>{if(!R)return;d.q.split(';').forEach((s,k)=>{const p=s.split(',').map(Number);R.notes[d.i+k]={t:p[0],m:p[1],d:p[2],st:0,hold:0}})};"

    // a note was hit: grade, timing error, score, combo, multiplier; play its sound and a burst on each lane
    "H.h=d=>{if(!R)return;const n=R.notes[d.i];if(!n)return;n.st=1;R.sc=d.sc;R.cb=d.cb;R.mx=d.mx;if(n.d>0)n.hold=1;R.jd={g:d.g,e:d.e,t:performance.now()};for(let l=0;l<5;l++)if(n.m&(1<<l)){R.fx.push({l:l,t:performance.now()});if(AC)pluck(PITCH[l],AC.currentTime)}};"

    // a note was missed: combo gone, dull sound
    "H.m=d=>{if(!R)return;const n=R.notes[d.i];if(n)n.st=2;R.cb=0;R.mx=1;R.jd={g:3,e:0,t:performance.now()};if(AC)tone(70,AC.currentTime,0.18,'square',0.12)};"

    // a press that matched no note: combo gone, small sound
    "H.x=d=>{if(!R)return;R.cb=0;R.mx=1;if(AC)noise(AC.currentTime,0.06,900,'bandpass',0.2)};"

    // a hold ended: held to the end (ok) or dropped
    "H.su=d=>{if(!R)return;const n=R.notes[d.i];if(n)n.hold=d.ok?2:3;R.sc=d.sc};"

    // results: score, stars, accuracy and counts
    "H.re=d=>{const s=SONGS[d.sg];$('r_song').textContent=s[0]+' · '+s[2];$('r_score').innerHTML=d.sc.toLocaleString()+(d.nb?`<span class='nb'>NEW BEST</span>`:'');$('r_stars').innerHTML='★'.repeat(d.st)+'<i>'+'★'.repeat(5-d.st)+'</i>';const it=[['Accuracy',d.acc+'%'],['Best combo',d.mc],['Notes',d.n],['Best score',d.best],['Perfect',d.p],['Great',d.gr],['Good',d.gd],['Missed',d.ms]];$('r_grid').innerHTML=it.map(x=>`<div><b>${x[1]}</b><span>${x[0]}</span></div>`).join('');R=null;scr('results','Guitar Zero · results')};"

    // schedules the backing drums and bass a little ahead of time (called every frame)
    "function backing(){if(!AC||!R)return;const ahead=pnow()+250,nb=R.bars*4;while(R.nextBeat<nb&&R.t0+R.nextBeat*R.beat<ahead){const i=R.nextBeat++,t=acAt(R.t0+i*R.beat),bar=Math.floor(i/4),b=i%4,h=R.beat/1000/2;if(bar===0){noise(t,0.04,6000,'highpass',b===0?0.5:0.3);continue}const root=[110,87.31,130.81,98][bar%4];if(b===0||b===2)kick(t);if(b===1||b===3){noise(t,0.16,1800,'bandpass',0.55);tone(190,t,0.08,'triangle',0.25)}noise(t,0.03,7000,'highpass',0.18);noise(t+h,0.03,7000,'highpass',R.lv>=2?0.14:0.08);if(R.lv>=2&&b===2)kick(t+h);tone(root,t,R.beat/1000*0.9,'triangle',0.32);if(R.lv>=1)tone(root*2,t+h,R.beat/1000*0.4,'triangle',0.12)}}"

    // sizes the canvas to its box (sharp on high-resolution screens) and returns its drawing context
    "function fit(cv){const r=window.devicePixelRatio||1,w=Math.round(cv.clientWidth*r),h=Math.round(cv.clientHeight*r);if(cv.width!==w||cv.height!==h){cv.width=w;cv.height=h}return cv.getContext('2d')}"

    // draws the note highway: lanes, beat lines, notes, holds, the strike line, effects and the score
    "function drawRush(){const cv=$('cv'),c=fit(cv),W=cv.width,Hh=cv.height,now=pnow(),st=now-R.t0,pn=performance.now(),k=Hh/900;c.clearRect(0,0,W,Hh);"

    // background: dark with a soft light behind the highway
    "const bg=c.createRadialGradient(W/2,Hh*0.1,10,W/2,Hh*0.1,Hh*1.1);bg.addColorStop(0,'#1b2133');bg.addColorStop(1,'#05060a');c.fillStyle=bg;c.fillRect(0,0,W,Hh);"

    // highway shape: strike line near the bottom, vanishing toward the top (perspective)
    "const sy=Hh*0.84,hy=Hh*0.05,wN=Math.min(W*0.62,Hh*0.95),K=2.6,p1=1/(1+K),cx=W/2,lw=wN/5;"

    // depth z (0 = strike line, 1 = far end) → screen y and size
    "const P=z=>{const p=1/(1+K*z),f=(1-p)/(1-p1);return [sy-(sy-hy)*f,p]};"

    // screen x of a lane's center at size s
    "const X=(l,s)=>cx+(l-2)*lw*s;"

    // the highway board
    "const [ya,sa]=P(-0.09),[yb,sb]=P(1);c.fillStyle='#0d1018';c.beginPath();c.moveTo(cx-2.5*lw*sa,ya);c.lineTo(cx+2.5*lw*sa,ya);c.lineTo(cx+2.5*lw*sb,yb);c.lineTo(cx-2.5*lw*sb,yb);c.closePath();c.fill();"

    // lane divider lines (unused lanes on easier songs are darker)
    "for(let l=0;l<=5;l++){c.strokeStyle=l===0||l===5?'#5a6377':'#262c3a';c.lineWidth=(l===0||l===5?3:1.5)*k;c.beginPath();c.moveTo(cx+(l-2.5)*lw*sa,ya);c.lineTo(cx+(l-2.5)*lw*sb,yb);c.stroke()}for(let l=R.ln;l<5;l++){c.fillStyle='rgba(0,0,0,.45)';c.beginPath();c.moveTo(cx+(l-2.5)*lw*sa,ya);c.lineTo(cx+(l-1.5)*lw*sa,ya);c.lineTo(cx+(l-1.5)*lw*sb,yb);c.lineTo(cx+(l-2.5)*lw*sb,yb);c.fill()}"

    // beat lines scrolling toward the player (bar lines brighter)
    "const b0=Math.max(0,Math.floor(st/R.beat)),b1=Math.ceil((st+LA)/R.beat);for(let b=b0;b<=b1&&b<=R.bars*4;b++){const z=(b*R.beat-st)/LA;if(z<0||z>1)continue;const [y,s]=P(z);c.strokeStyle=b%4===0?'rgba(255,255,255,.28)':'rgba(255,255,255,.09)';c.lineWidth=(b%4===0?2:1)*k*s*2;c.beginPath();c.moveTo(cx-2.5*lw*s,y);c.lineTo(cx+2.5*lw*s,y);c.stroke()}"

    // hold tails first (under the notes)
    "for(const n of R.notes){if(!n||!n.d||n.hold===2)continue;const zs=(n.t-st)/LA,ze=(n.t+n.d-st)/LA;if(ze<-0.1||zs>1)continue;const z0=Math.max(n.hold===1?0:-0.09,zs),z1=Math.min(1,ze);if(z1<=z0)continue;const [y0,s0]=P(z0),[y1,s1]=P(z1);for(let l=0;l<5;l++){if(!(n.m&(1<<l)))continue;const on=n.hold===1,dead=n.st===2||n.hold===3;c.fillStyle=dead?'rgba(110,116,130,.45)':on?COL[l]:COL[l]+'99';if(on){c.shadowColor=COL[l];c.shadowBlur=18*k}const w0=lw*s0*0.13,w1=lw*s1*0.13;c.beginPath();c.moveTo(X(l,s0)-w0,y0);c.lineTo(X(l,s0)+w0,y0);c.lineTo(X(l,s1)+w1,y1);c.lineTo(X(l,s1)-w1,y1);c.fill();c.shadowBlur=0}}"

    // the strike line and the 5 fret buttons (lit while held)
    "const [ys,ss]=P(0);c.strokeStyle='rgba(255,255,255,.55)';c.lineWidth=3*k;c.beginPath();c.moveTo(cx-2.5*lw*ss,ys);c.lineTo(cx+2.5*lw*ss,ys);c.stroke();for(let l=0;l<5;l++){const x=X(l,ss),r=lw*ss*0.36,dn=G.bm&(1<<l),used=l<R.ln;c.globalAlpha=used?1:0.3;c.fillStyle=dn?COL[l]:'#0b0d12';if(dn){c.shadowColor=COL[l];c.shadowBlur=30*k}c.beginPath();c.ellipse(x,ys,r,r*0.62,0,0,7);c.fill();c.shadowBlur=0;c.lineWidth=5*k;c.strokeStyle=COL[l];c.stroke();c.globalAlpha=1}"

    // the notes, far ones first so near ones cover them
    "for(let i=R.notes.length-1;i>=0;i--){const n=R.notes[i];if(!n||n.st===1)continue;const z=(n.t-st)/LA;if(z>1.02||z<-0.12)continue;const [y,s]=P(z);for(let l=0;l<5;l++){if(!(n.m&(1<<l)))continue;const x=X(l,s),r=lw*s*0.34,col=n.st===2?'#596070':COL[l];c.fillStyle='rgba(0,0,0,.45)';c.beginPath();c.ellipse(x,y+r*0.22,r,r*0.6,0,0,7);c.fill();c.fillStyle=col;c.beginPath();c.ellipse(x,y,r,r*0.6,0,0,7);c.fill();c.fillStyle='rgba(255,255,255,.85)';c.beginPath();c.ellipse(x,y-r*0.06,r*0.5,r*0.28,0,0,7);c.fill();c.fillStyle=col;c.beginPath();c.ellipse(x,y-r*0.04,r*0.3,r*0.17,0,0,7);c.fill()}}"

    // hit bursts: an expanding ring and sparks for 300 ms
    "R.fx=R.fx.filter(f=>pn-f.t<300);for(const f of R.fx){const a=(pn-f.t)/300,x=X(f.l,ss),r=lw*ss*(0.36+a*0.5);c.globalAlpha=1-a;c.strokeStyle=COL[f.l];c.lineWidth=6*k*(1-a);c.beginPath();c.ellipse(x,ys,r,r*0.62,0,0,7);c.stroke();c.fillStyle='#fff';for(let j=0;j<6;j++){const an=j/6*6.283+f.t,d=r*1.1;c.fillRect(x+Math.cos(an)*d,ys-Math.abs(Math.sin(an))*d*0.9,4*k,4*k)}c.globalAlpha=1}"

    // flames on frets while a hold is being held
    "for(const n of R.notes){if(n&&n.hold===1){for(let l=0;l<5;l++)if(n.m&(1<<l)){const x=X(l,ss),fl=lw*ss*(0.5+0.15*Math.sin(pn/40+l));c.fillStyle=COL[l]+'aa';c.beginPath();c.ellipse(x,ys-fl*0.5,lw*ss*0.18,fl*0.6,0,0,7);c.fill()}}}"

    // score (top left), combo and multiplier (bottom left of the highway), progress (top)
    "c.textAlign='left';c.fillStyle='#e8ebf2';c.font=`800 ${44*k}px system-ui`;c.fillText(R.sc.toLocaleString(),24*k,64*k);c.font=`600 ${16*k}px system-ui`;c.fillStyle='#8a92a6';c.fillText(R.nm+' · '+SONGS[R.sg][2],26*k,92*k);"

    // multiplier badge: grows a ring segment for every 10 notes in a row
    "const mx=Math.max(60*k,cx-2.5*lw*ss-110*k),my=ys-(cx-2.5*lw*ss-110*k<60*k?200:40)*k;c.lineWidth=10*k;c.strokeStyle='#202634';c.beginPath();c.arc(mx,my,46*k,0,7);c.stroke();c.strokeStyle=['#8a92a6','#3d8bff','#3ddc84','#f2c94c'][R.mx-1];c.beginPath();c.arc(mx,my,46*k,-1.571,-1.571+6.283*(R.mx>=4?1:(R.cb%10)/10));c.stroke();c.textAlign='center';c.fillStyle='#e8ebf2';c.font=`800 ${34*k}px system-ui`;c.fillText('x'+R.mx,mx,my+12*k);c.font=`600 ${15*k}px system-ui`;c.fillStyle='#8a92a6';c.fillText(R.cb+' combo',mx,my+76*k);"

    // progress bar along the top
    "const pr=Math.max(0,Math.min(1,st/R.len));c.fillStyle='#1d222d';c.fillRect(0,0,W,6*k);c.fillStyle='#f2c94c';c.fillRect(0,0,W*pr,6*k);"

    // judgement text above the strike line (with how early or late)
    "if(R.jd&&pn-R.jd.t<600){const a=1-(pn-R.jd.t)/600,g=R.jd.g;c.globalAlpha=a;c.textAlign='center';c.font=`900 ${40*k}px system-ui`;c.fillStyle=['#f2c94c','#3ddc84','#3d8bff','#ff4d5e'][g];c.lineWidth=6*k;c.strokeStyle='rgba(5,6,10,.85)';c.strokeText(['PERFECT','GREAT','GOOD','MISS'][g],cx,ys-180*k);c.fillText(['PERFECT','GREAT','GOOD','MISS'][g],cx,ys-180*k);if(g<3&&Math.abs(R.jd.e)>4){c.font=`600 ${17*k}px system-ui`;c.fillStyle='#c3c9d6';c.fillText(Math.abs(R.jd.e)+' ms '+(R.jd.e>0?'late':'early'),cx,ys-152*k)}c.globalAlpha=1}"

    // before the song: title, then the count-in numbers during bar 0
    "c.textAlign='center';if(st<0){c.fillStyle='#e8ebf2';c.font=`800 ${56*k}px system-ui`;c.fillText(R.nm,cx,Hh*0.42);c.font=`600 ${20*k}px system-ui`;c.fillStyle='#8a92a6';c.fillText('Get ready',cx,Hh*0.42+38*k)}else if(st<R.beat*4){c.fillStyle='rgba(232,235,242,'+(1-(st%R.beat)/R.beat)+')';c.font=`900 ${110*k}px system-ui`;c.fillText(String(Math.floor(st/R.beat)+1),cx,Hh*0.45)}"

    // leaving hint at the bottom
    "c.font=`500 ${13*k}px system-ui`;c.fillStyle='#5d6678';c.fillText('PAUSE button on the console: pause menu',cx,Hh-12*k)}"

    // clears the memory screen to its start state
    "function memReset(){M={q:'',t0:0,on:0,gap:0,lv:0,i:0,dl:0,ph:'start',lit:-1,litT:0,dlStart:0};$('mlv').textContent='COLOR RECALL';$('mst').textContent='Press any color to start';$('mdots').innerHTML='';$('mover').style.display='none';$('mtbar').style.width='0';$('mhint').textContent='Best: '+G.mb}"

    // builds the 5 pads once
    "function memPads(){$('mpads').innerHTML=COL.map((c,k)=>`<div class='mp' id='mp${k}' style='--cc:${c}'></div>`).join('')}"

    // draws the progress dots: how many colors of the sequence are already repeated
    "function memDots(){$('mdots').innerHTML=Array.from({length:M.lv},(x,i)=>`<i class='${i<M.i?'ok':''}'></i>`).join('')}"

    // the Pico shows a sequence: remember it and schedule each color's tone
    "H.ms=d=>{if(!M)memReset();Object.assign(M,{q:d.q,t0:d.t0/1000,on:d.on,gap:d.gap,lv:d.lv,i:0,ph:'show'});G.mb=d.best;$('mover').style.display='none';$('mlv').textContent='LEVEL '+d.lv;$('mst').textContent='Watch';$('mtbar').style.width='0';$('mhint').textContent='Best: '+G.mb;memDots();if(AC)for(let i=0;i<d.q.length;i++){const c=+d.q[i];tone(MTONE[c],acAt(M.t0+i*(d.on+d.gap)),d.on/1000,'triangle',0.35)}scr('mem','Color Recall · level '+d.lv)};"

    // the player's turn: which color is next and the deadline
    "H.mi=d=>{if(!M)memReset();Object.assign(M,{ph:'input',i:d.i,lv:d.lv,dl:d.dl/1000,dlStart:pnow()});$('mlv').textContent='LEVEL '+d.lv;$('mst').textContent='Your turn';memDots();scr('mem','Color Recall · level '+d.lv)};"

    // a right color: next dot, new deadline
    "H.mk=d=>{if(!M)return;M.i=d.i;M.dl=d.dl/1000;M.dlStart=pnow();memDots()};"

    // a whole round right: every dot green, short pause
    "H.mr=d=>{if(!M)return;M.i=M.lv;M.ph='pause';memDots();$('mst').textContent='Correct';if(AC){const t=AC.currentTime+0.05;tone(523.25,t,0.12,'triangle',0.25);tone(659.25,t+0.1,0.18,'triangle',0.25)}};"

    // game over: why, the right color, score and best
    "H.mo=d=>{if(!M)memReset();M.ph='over';G.mb=d.best;const why=d.why===1?'Wrong color: '+NM[d.l]+' instead of '+NM[d.x]:'Too slow: the next color was '+NM[d.x];$('mst').textContent='Game over';$('mover').innerHTML=`<p class='sub'>${why}</p><p class='big'>${d.sc} ${d.sc===1?'round':'rounds'}${d.nb?`<span class='nb'>NEW BEST</span>`:''}</p><p class='sub'>Best: ${d.best}</p>`;$('mover').style.display='block';$('mhint').textContent='Any button: play again';M.lit=d.x;M.litT=performance.now()+900;if(AC)tone(90,AC.currentTime,0.5,'sawtooth',0.25);scr('mem','Color Recall · game over')};"

    // a press on the player's turn: light the pad and play its tone at once
    "function memPress(l){if(!M)return;if(M.ph==='input'){M.lit=l;M.litT=performance.now()+220;if(AC)tone(MTONE[l],AC.currentTime,0.25,'triangle',0.35)}}"

    // draws the memory screen each frame: which pad is lit, and the 5-second timer
    "function drawMem(){if(!M)return;const now=pnow(),pn=performance.now();let lit=-1;if(M.ph==='show'){const k=Math.floor((now-M.t0)/(M.on+M.gap));if(k>=0&&k<M.q.length&&now-M.t0-k*(M.on+M.gap)<M.on)lit=+M.q[k]}if(pn<M.litT)lit=M.lit;for(let k=0;k<5;k++){const e=$('mp'+k);if(e)e.classList.toggle('lit',k===lit)}if(M.ph==='input'){const f=Math.max(0,Math.min(1,(M.dl-now)/5000));$('mtbar').style.width=(f*100)+'%';$('mtbar').style.background=f<0.3?'#ff4d5e':'#f2c94c'}else if(M.ph!=='input')$('mtbar').style.width='0'}"

    // beats of the check (Pico ms), presses, and whether it is running
    "let TAP=null;"

    // starts the check: ask the Pico for timing-check mode, then 16 beats at 100 BPM (4 to get the feel)
    "function tapStart(){if(G.m!==0){$('tapinf').textContent='Go back to the menu on the controller first.';return}audioOn();drawer(0);fetch('/tap?on=1').catch(()=>{});TAP={beats:[],err:[]};const t0=pnow()+1500;for(let i=0;i<16;i++)TAP.beats.push(t0+i*600);if(AC)TAP.beats.forEach((b,i)=>{noise(acAt(b),0.05,5000,'highpass',0.6);tone(i%4===0?1320:880,acAt(b),0.06,'square',0.12)});$('t_res').textContent='';setTimeout(tapEnd,1500+16*600+700)}"

    // a press during the check: how far from the nearest beat (counting only beats 5-16)
    "function tapPress(t){if(!TAP)return;let best=1e9;TAP.beats.slice(4).forEach(b=>{if(Math.abs(t-b)<Math.abs(best))best=t-b});if(Math.abs(best)<300)TAP.err.push(best)}"

    // the check is over: the middle error becomes the offset
    "function tapEnd(){if(!TAP)return;const e=TAP.err.slice().sort((a,b)=>a-b);let msg='Not enough presses on the beat. Try again from Settings.';if(e.length>=6){const med=Math.round(e[Math.floor(e.length/2)]),spread=Math.round(e[Math.floor(e.length*0.8)]-e[Math.floor(e.length*0.2)]);$('off').value=med;offSend();msg=`Offset set to ${med>0?'+':''}${med} ms (your presses varied by about ${spread} ms)`}$('t_res').textContent=msg;$('tapinf').textContent=msg;TAP=null;setTimeout(()=>fetch('/tap?on=0').catch(()=>{}),2500)}"

    // draws the flashing beat circle
    "function drawTap(){if(!TAP)return;const now=pnow();$('tbeat').classList.toggle('on',TAP.beats.some(b=>now>=b&&now-b<120))}"

    // sends the offset to the Pico and shows it
    "function offSend(){const v=+$('off').value;$('offv').textContent=(v>0?'+':'')+v+' ms';fetch('/set?off='+v).catch(()=>{})}"

    // offset slider
    "$('off').oninput=()=>{$('offv').textContent=(+$('off').value>0?'+':'')+$('off').value+' ms'};$('off').onchange=offSend;"

    // note speed slider
    "$('la').value=LA;$('lav').textContent=(LA/1000).toFixed(2)+' s';$('la').oninput=()=>{LA=+$('la').value;$('lav').textContent=(LA/1000).toFixed(2)+' s';saveSet()};"

    // volume slider
    "$('vol').value=Math.round(VOL*100);$('volv').textContent=Math.round(VOL*100)+'%';$('vol').oninput=()=>{VOL=$('vol').value/100;$('volv').textContent=$('vol').value+'%';if(MAS)MAS.gain.value=VOL;saveSet()};"

    // a live frame: sync the clock, follow the mode, light the controller picture, show the offset
    "let LAST=0;function onLive(d){syncAdd(d.t);LAST=performance.now();G.bm=d.b;padShow();if(d.m!==G.m)setMode(d.m);if(d.m===1&&d.s===0&&SCR!=='select')showSelect();if(document.activeElement!==$('off')&&+$('off').value!==d.o){$('off').value=d.o;$('offv').textContent=(d.o>0?'+':'')+d.o+' ms'}}"

    // draws the active screen every frame (in step with the display)
    "function frame(){if(SCR==='rush'&&R){backing();drawRush()}else{const cv=$('cv'),c=fit(cv);c.clearRect(0,0,cv.width,cv.height)}if(SCR==='mem')drawMem();if(SCR==='tap')drawTap();const ok=performance.now()-LAST<1500,ag=performance.now()-LAST;linkSet(!LAST||ag>3000?'off':ag>1000?'poor':'good');$('link').textContent=CLK===null?'waiting for data':`Live frames: ${ok?'arriving':'late'} · clock sync spread ${SPREAD.toFixed(1)} ms (smaller is better)`;requestAnimationFrame(frame)}"

    // build the controller pictures and the memory pads, then start drawing
    "padHtml('pad_menu');audioOn();memPads();requestAnimationFrame(frame);"

    // connect to the Pico's live stream (live frames go to onLive, named events to their handler); nothing for 3 s: open a fresh one
    "let es=null,EST=0;function esOpen(){if(es)es.close();EST=performance.now();es=new EventSource('/events');es.onmessage=e=>onLive(JSON.parse(e.data));Object.keys(H).forEach(n=>es.addEventListener(n,e=>H[n](JSON.parse(e.data))));es.onerror=()=>{$('where').textContent='Reconnecting'}}esOpen();setInterval(()=>{if(performance.now()-Math.max(LAST,EST)>3000)esOpen()},1000);"

    // end of the script and the page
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

    // one of guitar zero's connections (its page, song data or live stream)
    if (gz_web_gone(arg, NULL)) return;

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

// sends a short "ok" and closes the connection (answers for /set and /tap)
static void reply_ok(struct tcp_pcb *pcb) {

    // the whole reply
    static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";

    // send it
    tcp_write(pcb, ok, sizeof ok - 1, 0);

    // close the connection (lwIP finishes sending first)
    tcp_close(pcb);
}

// called when a browser sends a request (or closes the connection)
static err_t web_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {

    // p == NULL means the browser closed the connection
    if (p == NULL) {

        // one of guitar zero's connections
        gz_web_gone(arg, pcb);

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

    // more data on a connection guitar zero already answered: ignore it
    if (gz_web_busy(arg, pcb)) return ERR_OK;

    // guitar zero's page and data (everything under /gz)
    if (gz_web_request(pcb, req)) return ERR_OK;

    // the page asks for the live stream
    if (strncmp(req, "GET /events", 11) == 0) {

        // headers for Server-Sent Events: keep the connection open and don't cache
        static const char hdr[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n";

        // send the headers
        tcp_write(pcb, hdr, sizeof hdr - 1, 0);

        // push them out now
        tcp_output(pcb);

        // if another viewer was connected, close that older stream
        if (sse_pcb && sse_pcb != pcb) { tcp_arg(sse_pcb, NULL); tcp_abort(sse_pcb); }

        // this connection now receives the live data
        sse_pcb = pcb;

        // remember which pcb this is for the error callback
        tcp_arg(pcb, pcb);

        // the main loop sends this page the current screen
        sse_new = true;

        // keep the connection open
        return ERR_OK;
    }

    // the page sets the timing offset: /set?off=-30
    if (strncmp(req, "GET /set?", 9) == 0) {

        // find the setting in the request text
        char *v = strstr(req, "off=");

        // read it and keep it inside the allowed range
        if (v != NULL) { int o = atoi(v + 4); if (o > OFFSET_MAX_MS) o = OFFSET_MAX_MS; if (o < -OFFSET_MAX_MS) o = -OFFSET_MAX_MS; g_offset_ms = o; }

        // answer
        reply_ok(pcb);

        // done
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

// turns on Wi-Fi and creates the "PicoStation" network at 192.168.AP_SUBNET.1
static bool wifi_start(void) {

    // start the Wi-Fi chip; non-zero means it failed
    if (cyw43_arch_init()) return false;

    // join the console's network as the GUITAR controller (this file's own page is served too)
    ctl_begin(CTL_GUITAR, true);

    // guitar zero's song list for its page
    gz_build_songs_json();

    // start the web server (the console's TV shows /gz for Guitar Zero, / for Color Recall)
    cyw43_arch_lwip_begin(); web_start(); cyw43_arch_lwip_end();

    // success
    return true;
}


// ====================== MAIN ===================================

int main(void) {

    // start USB serial so printf works (only matters when plugged into a computer)
    stdio_init_all();

    // give the serial monitor a moment to connect
    sleep_ms(1500);

    // say hello
    printf("\nPicoStation button games v1 starting\n");

    // set up the 5 buttons
    buttons_init();

    // start Wi-Fi (this also enables the on-board LED); stop here if it fails
    if (!wifi_start()) { printf("Wi-Fi failed to start\n"); while (true) tight_loop_contents(); }

    // start on the menu
    select_game(MODE_MENU);

    // next time the loop should run
    absolute_time_t next = get_absolute_time();

    // counts loops, used to send a live frame every LIVE_EVERY loops
    uint32_t tick = 0;

    // ====================== MAIN LOOP: 1000 times per second ===================================

    while (true) {

        // schedule the next loop 1 ms after the last one (keeps timing exact)
        next = delayed_by_us(next, LOOP_US);

        // sleep until then (Wi-Fi keeps running in the background)
        sleep_until(next);

        // the Pico's clock now (µs since power-on)
        uint64_t now = time_us_64();

        // a page just connected: start its stream fresh with the current screen
        if (sse_new) { sse_new = false; outq_len = 0; send_hello(); }

        // the console link: hello, stick and buttons to the console, its answers
        ctl_poll();

        // the game the console asks for: 2 = Guitar Zero, 3 = Color Recall, 0 = none (waiting)
        static int console_game = -1;

        // only a fresh answer counts (a moment of lag must never restart or leave the game)
        bool fresh = time_us_64() - ctl_last_answer < 2000000u;

        // it changed: switch to that game (once per change)
        if (fresh && ctl_game_no != console_game) { console_game = ctl_game_no; if (console_game == 2) select_game(MODE_RUSH); else if (console_game == 3) select_game(MODE_MEMORY); else if (g_mode != MODE_MENU) select_game(MODE_MENU); }

        // freeze / unfreeze with the console's pause menu
        freeze_check(now);

        // read the buttons (judging happens right here, using the Pico's own clock)
        buttons_poll(now);

        // guitar zero: stick (strum and song list), frets, the song itself (it pauses itself with the console's pause menu
        // and goes back to its song list when the console asks), and its page 50 times a second
        if (g_mode == MODE_RUSH) {
            
            // stick and frets -dont update for popup pause
            gz_read_stick(); gz_lock_update(); gz_poll_frets(now); gz_poll_strum(now);

            // song list moves 100 times a second
            if (tick % 10 == 0) gz_poll_menu(now);

            // the game
            gz_update_game(now);

            // its page
            static uint64_t gz_next_push = 0;
            if (now >= gz_next_push) { gz_web_push(now); gz_next_push = now + GZ_PUSH_MS * 1000u; }
        }

        // color recall: showing, time limits, next rounds (not while frozen)
        if (g_mode == MODE_MEMORY && !g_frozen) mem_tick(now);

        // send waiting events to the page
        outq_flush();

        // 25 times a second: a live frame (also keeps the page's copy of the clock exact)
        if (++tick % LIVE_EVERY == 0) live_push();
    }
}

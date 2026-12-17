// Game logic (core 0). Fixed-point (fix15) state and physics, as PROJECT.md
// asks; sine values come from a table built once at start-up.
//
// Snowboard physics, per tick (see game.h for the idea):
//   turn rate  = edge * (v + V_PIVOT) / TURN_RADIUS       (smoothed, so turns build up)
//   heading   += turn rate * dt
//   a          = G_SLOPE * cos(heading)                   gravity along the board
//              - MU_G - DRAG * v^2 - EDGE_DRAG * |edge| * v  friction, air, carving
//   v         += a * dt   (never below 0; at rest, static friction holds the board)
//   downhill  = v * cos(heading)   -> objects scroll towards the rider
//   across    = v * sin(heading)   -> rider moves across the run
// A gate is scored when it reaches z = 0: passed if the rider is between
// its signs, missed otherwise.

#include "game.h"

#include <math.h>
#include <string.h>
#include "config.h"

// Distances in metres, speeds in m/s
#define Z_FAR            int2fix15(60)    // objects appear this far ahead
#define Z_GONE           (-int2fix15(1))  // and are removed once behind the skier

#define GATE_SPACING     int2fix15(18)
#define POLE_SPACING     int2fix15(6)
#define TREE_SPACING     int2fix15(8)
#define DOT_SPACING      float2fix15(2.5f)

// Physics
#define SLOPE_DEG        25.0f                // a steep red/black run
#define G_SLOPE          float2fix15(9.81f * 0.42262f)   // g * sin(25 deg) = 4.15 m/s^2
#define MU_G             float2fix15(0.06f * 9.81f * 0.90631f) // snow friction: mu * g * cos(25 deg)
#define DRAG             float2fix15(0.008f)  // air drag per (m/s)^2: top speed about 80 km/h
#define EDGE_DRAG        float2fix15(0.25f)   // extra slowing per m/s when on a hard edge
#define TURN_RADIUS      float2fix15(4.5f)    // metres, at full edge
#define V_PIVOT          float2fix15(3.5f)    // adds to the speed in the carve rate
#define PIVOT_DPS        float2fix15(120.0f)  // turn rate at full edge when slow or stuck
#define RATE_SMOOTH      float2fix15(0.25f)   // how quickly the turn rate follows the edge
#define HEADING_START    (-int2fix15(90))     // in the menu: board across the slope (nose left)
#define HEADING_RUN      (-int2fix15(15))     // a run starts nose almost downhill, so it gets going
#define HEADING_MAX      int2fix15(65)        // never fully across the slope, so a run never stalls
#define RAD2DEG          float2fix15(57.2958f)
#define GRIP_FLAT        float2fix15(2.5f)    // 1/s: how fast travel follows the nose on a flat board (skid)
#define GRIP_EDGE        float2fix15(9.0f)    // extra 1/s on a full edge (clean carve)
#define SKID_DRAG        float2fix15(1.2f)    // slowing per m/s for a fully sideways board
#define RUN_HALF_M       int2fix15(22)        // half-width of the run in metres

#define GATE_HALF_START  float2fix15(0.24f)
#define GATE_HALF_MIN    float2fix15(0.15f)
#define GATE_HALF_STEP   float2fix15(0.0033f)  // gates narrow a little each time
#define GATE_X_MAX       float2fix15(0.65f)
#define GATE_X_JUMP      float2fix15(0.33f)   // max sideways step between gates

#define START_LEAN       float2fix15(0.6f)    // lean forward (toe side) this far ...
#define START_HOLD_MS    1000                 // ... for this long to start

#define SCORE_GATE       10
#define SCORE_MISS       5
#define SCORE_CRASH      10

// Obstacles: OBSTACLES_PER_GAP between each pair of gates, off the line from gate to gate
#define ROCK_HALF        float2fix15(0.060f)   // half-width of a rock, in run half-widths
#define RIDER_HALF       float2fix15(0.028f)   // half-width of the rider's board footprint
#define CRASH_MS         GAME_CRASH_MS        // time down after a crash
#define OBSTACLE_PCT     75                   // chance that each slot gets one
#define OBSTACLES_PER_GAP 2                   // between each pair of gates
#define OBST_OFF_MIN     float2fix15(0.15f)   // sideways distance from the gate-to-gate line ...
#define OBST_OFF_SPREAD  float2fix15(0.065f)   // ... plus up to twice this, at random
#define OBST_X_MAX       float2fix15(0.88f)   // keep obstacles on the run

static game_view_t g;
static uint32_t rng;
static fix15 next_gate, next_pole, next_tree, next_dot;  // metres until the next spawn
static uint16_t gates_spawned;
static fix15 last_gate_x;
static uint32_t lean_ms;
static bool on_edge;
static fix15 heading_rate;             // deg/s, smoothed
static fix15 sin_table[91];            // sin(0..90 deg), fix15

// sin of an angle in fix15 degrees, from the table with linear interpolation
static fix15 sin_deg(fix15 a) {
    while (a >  int2fix15(180)) a -= int2fix15(360);
    while (a < -int2fix15(180)) a += int2fix15(360);
    bool neg = a < 0;
    if (neg) a = -a;
    if (a > int2fix15(90)) a = int2fix15(180) - a;
    int i = fix2int15(a);
    fix15 frac = a - int2fix15(i);
    fix15 v = (i >= 90) ? sin_table[90]
                        : sin_table[i] + multfix15(sin_table[i + 1] - sin_table[i], frac);
    return neg ? -v : v;
}

static fix15 cos_deg(fix15 a) { return sin_deg(a + int2fix15(90)); }

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
static uint32_t rand32(void) {          // xorshift32
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

// Uniform in [-1, +1) as fix15
static fix15 rand_unit(void) {
    return (fix15)((int32_t)(rand32() >> 16) - 32768);
}

static fix15 clampf15(fix15 v, fix15 lo, fix15 hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void add_obj(uint8_t kind, uint8_t variant, fix15 x, fix15 z, fix15 half_w) {
    if (g.n_obj >= GAME_MAX_OBJ) return;   // full: skip this one, nothing breaks
    game_obj_t *o = &g.obj[g.n_obj++];
    o->kind = kind;
    o->variant = variant;
    o->x = x;
    o->z = z;
    o->half_w = half_w;
}

static void spawn_gate(fix15 z) {
    fix15 x = last_gate_x + multfix15(rand_unit(), GATE_X_JUMP);
    x = clampf15(x, -GATE_X_MAX, GATE_X_MAX);
    fix15 half = GATE_HALF_START - (fix15)gates_spawned * GATE_HALF_STEP;
    if (half < GATE_HALF_MIN) half = GATE_HALF_MIN;
    add_obj(OBJ_GATE, (uint8_t)(gates_spawned & 1), x, z, half);
    // obstacles on the way from the previous gate to this one, each to one
    // side of the straight line between the two gates, so there is always a
    // clear way through
    if (gates_spawned > 0) {
        for (int i = 1; i <= OBSTACLES_PER_GAP; i++) {
            if (rand32() % 100u >= OBSTACLE_PCT) continue;
            fix15 t = (fix15)((int2fix15(1) * i) / (OBSTACLES_PER_GAP + 1));      // 0..1 along the gap
            fix15 line = last_gate_x + multfix15(x - last_gate_x, t);
            fix15 off = OBST_OFF_MIN + multfix15(rand_unit() + int2fix15(1), OBST_OFF_SPREAD);
            fix15 rx = (rand32() & 1) ? line + off : line - off;
            if (rx > OBST_X_MAX || rx < -OBST_X_MAX) rx = (rx > line) ? line - off : line + off;
            rx = clampf15(rx, -OBST_X_MAX, OBST_X_MAX);
            add_obj(OBJ_ROCK, (uint8_t)((rand32() % 3u) == 0), rx,
                    z - GATE_SPACING + multfix15(GATE_SPACING, t), ROCK_HALF);
        }
    }
    last_gate_x = x;
    gates_spawned++;
}

static void spawn_scenery(fix15 z, uint8_t kind) {
    switch (kind) {
    case OBJ_POLE:
        add_obj(OBJ_POLE, 0, -int2fix15(1), z, 0);
        add_obj(OBJ_POLE, 0,  int2fix15(1), z, 0);
        break;
    case OBJ_TREE: {
        // beside the slope, 1.2 to 1.8 half-widths out, random side
        fix15 out = float2fix15(1.5f) + multfix15(rand_unit(), float2fix15(0.3f));
        add_obj(OBJ_TREE, (uint8_t)(rand32() & 1), (rand32() & 1) ? out : -out, z, 0);
        break;
    }
    case OBJ_DOT:
        add_obj(OBJ_DOT, (uint8_t)(rand32() & 1), rand_unit(), z, 0);
        break;
    }
}

// Move everything towards the skier by d metres, spawn new objects at the
// far end, and score gates that reach the skier. Returns GAME_EV_* bits.
static uint32_t scroll(fix15 d, bool gates_on) {
    uint32_t ev = 0;

    // move and score
    int keep = 0;
    for (int i = 0; i < g.n_obj; i++) {
        game_obj_t o = g.obj[i];
        fix15 z_before = o.z;
        o.z -= d;
        if (o.kind == OBJ_GATE && z_before > 0 && o.z <= 0 && g.state == GS_RUN) {
            g.gates_total++;
            if (absfix15(o.x - g.skier_x) < o.half_w) {
                g.gates_passed++;
                g.score += SCORE_GATE;
                g.last_event = GAME_EV_GATE;
                ev |= GAME_EV_GATE;
            } else {
                g.gates_missed++;
                g.score -= SCORE_MISS;
                if (g.score < 0) g.score = 0;
                g.last_event = GAME_EV_MISS;
                ev |= GAME_EV_MISS;
            }
            g.last_event_ms = g.run_ms;
        }
        if (o.kind == OBJ_ROCK && z_before > 0 && o.z <= 0 && g.state == GS_RUN &&
            absfix15(o.x - g.skier_x) < o.half_w + RIDER_HALF) {
            g.crashes++;
            g.score -= SCORE_CRASH;
            if (g.score < 0) g.score = 0;
            g.crash_ms = CRASH_MS;
            g.waiting_body = true;
            g.crash_side = (g.skier_x < o.x) ? -1 : 1;
            g.last_event = GAME_EV_CRASH;
            g.last_event_ms = g.run_ms;
            ev |= GAME_EV_CRASH;
            continue;                           // knocked aside: gone
        }
        if (o.z > Z_GONE) g.obj[keep++] = o;
    }
    g.n_obj = (uint8_t)keep;

    // spawn at the far end, keeping exact spacing
    next_pole -= d;
    while (next_pole <= 0) { spawn_scenery(Z_FAR + next_pole, OBJ_POLE); next_pole += POLE_SPACING; }
    next_tree -= d;
    while (next_tree <= 0) { spawn_scenery(Z_FAR + next_tree, OBJ_TREE); next_tree += TREE_SPACING; }
    next_dot -= d;
    while (next_dot <= 0)  { spawn_scenery(Z_FAR + next_dot, OBJ_DOT);  next_dot += DOT_SPACING; }
    if (gates_on) {
        next_gate -= d;
        while (next_gate <= 0) {
            if (gates_spawned < SKI_RUN_GATES) spawn_gate(Z_FAR + next_gate);
            next_gate += GATE_SPACING;
        }
    }
    return ev;
}

// Empty slope with scenery from the skier to the horizon (no gates)
static void reset_scene(void) {
    g.n_obj = 0;
    next_pole = next_tree = next_dot = 0;
    next_gate = GATE_SPACING;
    // scroll a full screen of scenery into view, in small steps
    for (int i = 0; i < 60; i++) scroll(int2fix15(1), false);
}

static void enter_menu(void) {
    g.state = GS_MENU;
    g.state_ms = 0;
    g.speed = 0;
    lean_ms = 0;
    g.crash_ms = 0;
    g.waiting_body = false;
    // drop leftover gates and obstacles, keep the scenery
    int keep = 0;
    for (int i = 0; i < g.n_obj; i++) {
        if (g.obj[i].kind != OBJ_GATE && g.obj[i].kind != OBJ_ROCK) g.obj[keep++] = g.obj[i];
    }
    g.n_obj = (uint8_t)keep;
}

static void start_run(void) {
    g.state = GS_RUN;
    g.state_ms = 0;
    g.run_ms = 0;
    g.score = 0;
    g.gates_passed = g.gates_missed = g.gates_total = 0;
    g.crashes = 0;
    g.crash_ms = 0;
    g.waiting_body = false;
    g.last_event = 0;
    g.skier_x = 0;
    g.speed = 0;                        // start at rest ...
    g.heading = HEADING_RUN;            // ... pointing almost downhill, so gravity
    g.course = HEADING_RUN;             //     gets the board moving without steering
    g.dist = 0;
    heading_rate = 0;
    gates_spawned = 0;
    last_gate_x = 0;
    on_edge = false;
    // place the first gates part way down the slope so the action starts soon
    for (int z = 24; z < 60; z += 18) spawn_gate(int2fix15(z));
    next_gate = GATE_SPACING - int2fix15(60 - 42);
}

// ---------------------------------------------------------------------------
// public
// ---------------------------------------------------------------------------
void game_init(uint32_t seed) {
    memset(&g, 0, sizeof g);
    for (int d = 0; d <= 90; d++) sin_table[d] = float2fix15(sinf((float)d * 0.0174533f));
    g.heading = HEADING_START;
    rng = seed ? seed : 0x5EED1234u;
    reset_scene();
    enter_menu();
}

uint32_t game_update(fix15 steer, bool start, uint32_t dt_ms) {
    uint32_t ev = 0;
    fix15 dt = (fix15)(((int32_t)dt_ms << 15) / 1000);
    g.steer = steer;
    g.edge = steer;                     // board tilt = edge angle (+ toe side, - heel side)
    g.state_ms += dt_ms;

    switch (g.state) {
    case GS_MENU:
        // ease the skier back to the middle; lean forward and hold to start
        g.skier_x -= multfix15(g.skier_x, float2fix15(0.1f));
        g.heading = HEADING_START;
        g.course = HEADING_START;
        g.speed = 0;
        lean_ms = (steer > START_LEAN) ? lean_ms + dt_ms : 0;
        if (start || lean_ms >= START_HOLD_MS) {
            start_run();
            ev |= GAME_EV_START;
        }
        break;

    case GS_RUN: {
        // Keep the rider down and the run paused until the body task completes.
        if (g.waiting_body) {
            g.speed = 0;
            heading_rate = 0;
            // Keep 1 ms after the fall animation so the renderer stays down.
            g.crash_ms = g.crash_ms > dt_ms ? g.crash_ms - dt_ms : 1;
            break;
        }
        g.run_ms += dt_ms;

        // A collision on the last gate must still wait for recovery.
        if (g.gates_total >= SKI_RUN_GATES) {
            g.state = GS_RESULT;
            g.state_ms = 0;
            if (g.score > g.best) g.best = g.score;
            ev |= GAME_EV_END;
            break;
        }

        // --- turning: the edge sets a turn rate that grows with speed ---------
        // At low speed (stuck, or just after a crash) the rider pivots the
        // board at a fixed rate instead, so getting going again is quick.
        fix15 omega = divfix(multfix15(multfix15(steer, g.speed + V_PIVOT), RAD2DEG), TURN_RADIUS);
        fix15 pivot = multfix15(steer, PIVOT_DPS);
        if (absfix15(pivot) > absfix15(omega)) omega = pivot;
        heading_rate += multfix15(omega - heading_rate, RATE_SMOOTH);
        g.heading += multfix15(heading_rate, dt);
        if (g.heading >  HEADING_MAX) { g.heading =  HEADING_MAX; heading_rate = 0; }
        if (g.heading < -HEADING_MAX) { g.heading = -HEADING_MAX; heading_rate = 0; }

        // --- grip: where the board actually travels ------------------------
        // The nose turns first; the direction of travel follows it. On a hard
        // edge the board grips and carves (travel follows almost at once); on a
        // flat board it skids sideways, which also scrubs speed.
        if (g.speed < float2fix15(0.3f)) {
            g.course = g.heading;                       // at rest: no skid
        } else {
            fix15 grip = GRIP_FLAT + multfix15(GRIP_EDGE, absfix15(steer));
            fix15 k = multfix15(grip, dt);
            if (k > int2fix15(1)) k = int2fix15(1);
            g.course += multfix15(g.heading - g.course, k);
        }
        fix15 skid = absfix15(sin_deg(g.heading - g.course));   // 0 = carving, 1 = fully sideways

        // --- speed: gravity along the travel direction against friction, air,
        //     edge and skid ---------------------------------------------------
        fix15 c = cos_deg(g.course);
        fix15 drive = multfix15(G_SLOPE, c);            // negative when travelling uphill
        fix15 resist = MU_G
                     + multfix15(DRAG, multfix15(g.speed, g.speed))
                     + multfix15(multfix15(EDGE_DRAG, absfix15(steer)), g.speed)
                     + multfix15(multfix15(SKID_DRAG, skid), g.speed);
        fix15 acc;
        if (g.speed > 0)          acc = drive - resist;
        else if (drive > MU_G)    acc = drive - MU_G;   // breaks away from rest
        else                      acc = 0;              // static friction holds it
        g.speed += multfix15(acc, dt);
        if (g.speed < 0) g.speed = 0;

        // --- motion: downhill part scrolls the run, across part moves the rider
        fix15 v_down = multfix15(g.speed, c);
        if (v_down < 0) v_down = 0;
        fix15 v_across = multfix15(g.speed, sin_deg(g.course));
        g.skier_x += multfix15(divfix(v_across, RUN_HALF_M), dt);

        bool edge = g.skier_x >= int2fix15(1) || g.skier_x <= -int2fix15(1);
        g.skier_x = clampf15(g.skier_x, -int2fix15(1), int2fix15(1));
        if (edge) {                                     // brushing the fence scrubs speed
            g.speed = multfix15(g.speed, float2fix15(0.99f));
            // ... and turns a board that points into the fence back down the
            // hill, so the rider does not get stuck against it
            bool outward = (g.skier_x > 0) == (g.heading > 0);
            if (outward) {
                g.heading -= multfix15(g.heading, float2fix15(0.10f));
                g.course  -= multfix15(g.course,  float2fix15(0.10f));
                if ((heading_rate > 0) == (g.heading > 0)) heading_rate = 0;
            }
            if (!on_edge) ev |= GAME_EV_EDGE;
        }
        on_edge = edge;

        g.dist += multfix15(v_down, dt);
        ev |= scroll(multfix15(v_down, dt), true);

        if (g.gates_total >= SKI_RUN_GATES && !g.waiting_body) {
            g.state = GS_RESULT;
            g.state_ms = 0;
            if (g.score > g.best) g.best = g.score;
            ev |= GAME_EV_END;
        }
        break;
    }

    case GS_RESULT:
        g.speed = 0;
        if (start) {
            enter_menu();
            start_run();
            ev |= GAME_EV_START;
        } else if (g.state_ms >= SKI_RESULT_SECONDS * 1000u) {
            enter_menu();
        }
        break;
    }
    return ev;
}

void game_body_completed(void) {
    if (g.state != GS_RUN || !g.waiting_body) return;
    g.waiting_body = false;
    g.crash_ms = 0;
    g.heading = int2fix15(20 * g.crash_side);
    g.course = g.heading;
}

const game_view_t *game_view(void) {
    return &g;
}

// =======================================================================================
// bowling_complete.c 
// =======================================================================================

// ====================== INCLUDES ===================================

// standard input/output: printf debug messages over USB serial
#include <stdio.h>

// string helpers: memset, memcpy, strncmp, strlen
#include <string.h>

// math: sqrtf and fabsf for swing calculations
#include <math.h>

// pico basics: GPIO, sleep, timers
#include "pico/stdlib.h"

// wi-fi chip driver (also drives the on-board LED)
#include "pico/cyw43_arch.h"

// second core: the bowling physics runs there so sensors and Wi-Fi never stall
#include "pico/multicore.h"

// for reading settings from the web page
#include <stdlib.h>

// i2c hardware for the IMU
#include "hardware/i2c.h"

// lwIP UDP: used by the tiny DHCP server
#include "lwip/udp.h"

// lwIP TCP: used by the web server
#include "lwip/tcp.h"

// lwIP network interface: to set the access point's IP address
#include "lwip/netif.h"

// ====================== DEFINES ===================================

// green grip button on GP16 sends BT_18 (grip in bowling)
#define CTL_PIN_B18 16

// white button on GP20 sends BT_16 (multiplayer controls)
#define CTL_PIN_B16 20

// black button on GP17 sends BT_17 (multiplayer)
#define CTL_PIN_B17 17

// the thumbstick has no push switch 
#define CTL_PIN_SW  -1

// thumbstick x on GP26 (ADC0)
#define CTL_PIN_X   26

// thumbstick y on GP27 (ADC1)
#define CTL_PIN_Y   27

// the console link
#include "controller_link.h"

// ====================== CHANGEABLE SETTINGS ===================================

// wi-fi network name the Pico creates 
#define WIFI_SSID      "PicoBowl"

// wi-fi password 
#define WIFI_PASS      "bowling4760"

// third number of the Pico's address: 192.168.AP_SUBNET.1 (pick 2..254 unique per group)
#define AP_SUBNET      22

// wi-fi channel: 1, 6 or 11 are least crowded
#define WIFI_CHANNEL   11


// arm length (meters) used if the practice swing is too small to measure one
#define ARM_DEFAULT_M  0.60f

// shortest arm length the practice swing may report
#define ARM_MIN_M      0.35f

// longest arm length the practice swing may report 
#define ARM_MAX_M      0.80f


// swing speed (deg/s) that counts as "the arm started moving" from READY STATE
#define MOVE_START_DPS 40.0f

// forward speed (deg/s) that switches BACKSWING into FORWARD
#define FORWARD_DPS    30.0f

// hand speed (mph) for a release that is "too gentle"
#define GENTLE_MPH     1.0f

// hand speed (mph) for SLOW to MEDIUM 
#define SLOW_MPH       3.0f

// hand speed (mph) for MEDIUM to FAST 
#define FAST_MPH       5.0f

// hand speed (mph) too fast (page gives warning)
#define SAFE_MPH       8.0f


// lane speed = LANE_BASE_MPH + LANE_GAIN x hand speed 
#define LANE_BASE_MPH  12.0f

// how much lane speed each mph of hand speed adds
#define LANE_GAIN      1.3f

// slowest lane speed the game will roll
#define LANE_MIN_MPH   8.0f

// fastest lane speed the game will roll
#define LANE_MAX_MPH   21.0f


// calibration: how far (deg) the arm may drift from where the capture started before it restarts
#define CAL_MAX_DRIFT_DEG 20.0f

// calibration: samples spinning faster than this (deg/s) are skipped as fidgeting
#define CAL_FIDGET_DPS    60.0f

// calibration: most samples one pose capture may take (300 = 3 secs) before giving up
#define CAL_MAX_SAMPLES   300


// how strongly gravity pulls the arm angle back to the truth each sample (0.03 = ~0.3s)
#define K_ARM          0.03f

// gyro readings smaller than this (deg/s) are treated as zero so a still arm doesn't drift
#define GYRO_DEADBAND  1.0f

// number of samples averaged at release (5 x 10 ms = the last 50 ms before letting go)
#define REL_WINDOW     5

// ====================== PINS ===================================

// i2c data pin to the IMU (pin 16)
#define PIN_SDA        12

// i2c clock pin to the IMU (pin 17)
#define PIN_SCL        13

// imu interrupt pin (pin 15)
#define PIN_INT        11

// grip button pin (pin 21 = GP16, the green button)
#define PIN_GRIP       16

// which I2C block GP12/GP13 belong to (both are I2C0 pins)
#define IMU_I2C        i2c0

// ====================== MPU-6050 REGISTERS ===================================

// 7-bit I2C address of the IMU when AD0 is low
#define MPU_ADDR       0x68

// power management register: write 0 to wake the chip (it starts asleep)
#define REG_PWR_MGMT_1 0x6B

// digital low-pass filter register
#define REG_CONFIG     0x1A

// gyro range register
#define REG_GYRO_CFG   0x1B

// accelerometer range register
#define REG_ACCEL_CFG  0x1C

// first data register: 14 bytes = accel X,Y,Z, temperature, gyro X,Y,Z
#define REG_DATA       0x3B

// "Who am I" register: reads 0x68 on a real MPU-6050 
#define REG_WHO_AM_I   0x75

// gyro scale for the +/- 2000 deg/s range: 16.4 counts per deg/s
#define GYRO_LSB_DPS   16.4f

// accel scale for the +/-8 g range: 4096 counts per g
#define ACCEL_LSB_G    4096.0f

// ====================== TIMING ===================================

// sensor loop period: 10 ms = 100 samples per second
#define LOOP_US        10000

// same period in seconds, used to integrate angle
#define DT_S           0.010f

// send a frame to the browser every 4th sample = 25 times per second
#define PUSH_EVERY     4

// ====================== SWING STATES ===================================

// grip not held: waiting for the player to pick up the ball
#define ST_IDLE        0

// grip held: ready to start the swing
#define ST_READY       1

// arm moving backwards (wind-up)
#define ST_BACK        2

// arm moving forwards toward the release point
#define ST_FORWARD     3

// grip released: show the result of the throw
#define ST_RESULT      4

// calibration step 1: arm hanging straight down
#define ST_CAL_DOWN    5

// calibration step 2: arm straight out in front
#define ST_CAL_FRONT   6

// calibration step 3: gentle practice swing (measures arm length)
#define ST_CAL_SWING   7

// ====================== GLOBAL STATE ===================================

// gyro offsets measured at start-up while the pad is still (deg/s)
static float gyro_bias[3];

// latest gyro reading with offsets removed (deg/s) for the IMU's X, Y, Z
static float gyro[3];

// latest accelerometer reading (g) for the IMU's X, Y, Z
static float accel[3];

// true if the IMU answered at start-up
static bool imu_ok = false;

// current state (calibration starts automatically)
static int state = ST_CAL_DOWN;

// set by the web page ("Recalibrate" button), handled by the main loop
static volatile bool cal_request = false;

// true once all three calibration steps are done
static bool cal_done = false;

// message for the page: 0 none, 1 moved, 2 bad poses, 3 swing too small, 4 done
static int cal_msg = 0;

// angle between the two calibration poses (deg), shown if it was wrong
static float cal_angle = 0.0f;

// "up" direction with the arm hanging down
static float up1[3];

// "up" direction with the arm held straight out in front
static float up2[3];

// swing axis: forward swing = positive rotation about it 
static float ax_L[3];

// arm axis: from the shoulder toward the hand
static float ax_A[3];

// third axis: forward when the arm hangs down 
static float ax_N[3];

// this player's arm length in meters (measured by the practice swing)
static float arm_m = ARM_DEFAULT_M;

// true while a calibration pose is being captured
static bool capturing = false;

// samples collected so far in the current pose capture (50 = 0.5s)
static int cap_n = 0;

// running sum of accelerometer readings during the pose capture
static float cap_sum[3];

// direction of "up" when the capture started (used to spot big position changes)
static float cap_ref[3];

// samples looked at so far in this capture (good + skipped)
static int cap_tries = 0;

// samples in a row where the arm was far from the starting position
static int cap_far = 0;

// true once the grip is pressed during the practice swing
static bool pr_started = false;

// practice swing: arm angle from straight down (deg)
static float pr_ang = 0.0f;

// practice swing: least-squares sums for the arm length fit
static float pr_num = 0.0f, pr_den = 0.0f;

// practice swing: how many samples were fast enough to use
static int pr_count = 0;

// spin speed (deg/s) about the swing axis: negative = backwards, positive = forwards
static float w_L = 0.0f;

// spin speed (deg/s) about the arm axis = wrist twist
static float w_A = 0.0f;

// spin speed (deg/s) about the third axis = swinging off to the side
static float w_N = 0.0f;

// true once the IMU-only orientation tracking is running (after calibration step 2)
static bool orient_on = false;

// swing spin speed on the previous sample (deg/s), to work out the swing's acceleration
static float prev_wL = 0.0f;

// arm angle relative to straight down (deg): negative = behind you 
static float arm_angle = 0.0f;

// deepest backswing angle reached this throw (deg)
static float back_peak = 0.0f;

// fastest forward spin reached this throw (deg/s)
static float fwd_peak = 0.0f;

// current hand speed (mph) = spin speed x arm length
static float hand_mph = 0.0f;

// speed tier during the forward swing: 0 slow, 1 medium, 2 fast
static int tier = 0;

// last REL_WINDOW samples of each spin speed, averaged at release
static float rb_L[REL_WINDOW], rb_A[REL_WINDOW], rb_N[REL_WINDOW];

// where the next sample goes in those little ring buffers
static int rb_i = 0;

// debounced grip state: true = held
static bool grip = false;

// grip state on the previous sample (to spot a fresh press)
static bool grip_prev = false;

// how many samples in a row the raw grip reading disagreed with 'grip'
static int grip_count = 0;

// number of completed throws since power-on
static int throws = 0;

// verdict of the last throw: 0 slow, 1 medium, 2 fast, 3 too gentle, 4 dropped early
static int last_verdict = 0;

// true if the last throw was swung harder than SAFE_MPH
static bool last_hard = false;

// last throw: hand speed at release, lane speed, peak hand speed (mph)
static float last_hand = 0, last_lane = 0, last_peak = 0;

// last throw: deepest backswing and release angle (deg)
static float last_back = 0, last_rel_angle = 0;

// wrist turn shown on the page (deg): wrist twist speed from the IMU added up since the grip was last pressed
static float wrist_turn = 0.0f;

// wrist turn angle at the moment of release (deg)
static float last_wrist = 0.0f;

// last throw: swing aim (deg, + = right) and wrist twist (deg/s)
static float last_aim = 0, last_twist = 0;

// ====================== MATH HELPERS ===================================

// dot product of two 3-D vectors (how much they point the same way)
static float dot3(const float *a, const float *b) {
    // multiply matching parts and add them up
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// cross product of two 3-D vectors (a vector at right angles to both)
static void cross3(const float *a, const float *b, float *out) {
    // x part
    out[0] = a[1] * b[2] - a[2] * b[1];

    // y part
    out[1] = a[2] * b[0] - a[0] * b[2];

    // z part
    out[2] = a[0] * b[1] - a[1] * b[0];
}

// scales a vector to length 1; returns false if it was (almost) zero
static bool norm3(float *v) {

    // length of the vector
    float m = sqrtf(dot3(v, v));

    // too short to have a direction
    if (m < 1e-6f) return false;

    // divide each part by the length
    for (int i = 0; i < 3; i++) v[i] /= m;

    // done
    return true;
}

// keeps x between lo and hi
static float clampf(float x, float lo, float hi) {

    // below the range -> lo, above -> hi, otherwise unchanged
    return x < lo ? lo : (x > hi ? hi : x);
}

// spin speed (deg/s) -> hand speed (mph): v = omega(rad/s) x arm length, 1 m/s = 2.237 mph
static float dps_to_hand_mph(float dps) {

    // deg -> rad (x 0.0174533), times player's measured arm length, m/s -> mph
    return fabsf(dps) * 0.0174533f * arm_m * 2.237f;
}

// picks the speed tier for a hand speed in mph
static int mph_to_tier(float mph) {

    // below the slow limit -> slow (0)
    if (mph < SLOW_MPH) return 0;

    // below the fast limit -> medium (1)
    if (mph < FAST_MPH) return 1;

    // otherwise -> fast (2)
    return 2;
}

// hand speed (mph) -> ball speed down the lane (mph)
// bowler's hand moves at about ball speed, so
// full swings map close to 1:1; 
// gentle swings (under 5 mph) get a boost so they still roll 10-16 mph
static float hand_to_lane_mph(float hand) {

    // gentle swing: 10 mph + 1.2 per mph of hand speed 
    if (hand <= 5.0f) return clampf(10.0f + 1.2f * hand, LANE_MIN_MPH, LANE_MAX_MPH);

    // full swing: carries on from 16 mph, half a mph per extra mph of hand speed, capped at 21 mph
    return clampf(16.0f + 0.5f * (hand - 5.0f), LANE_MIN_MPH, LANE_MAX_MPH);
}

// ====================== IMU (MPU-6050 OVER I2C) ===================================

// writes one byte into one IMU register
static void imu_write(uint8_t reg, uint8_t value) {

    // bytes to send: first the register number, then the value
    uint8_t buf[2] = { reg, value };

    // send both bytes and finish with a STOP condition (false = don't keep the bus)
    i2c_write_blocking(IMU_I2C, MPU_ADDR, buf, 2, false);
}

// reads 'len' bytes starting at register 'reg'; returns true if it worked
static bool imu_read(uint8_t reg, uint8_t *out, int len) {

    // tell the IMU which register to start at; true = keep the bus (repeated START next)
    int w = i2c_write_blocking(IMU_I2C, MPU_ADDR, &reg, 1, true);

    // if the IMU didn't acknowledge, report failure
    if (w != 1) return false;

    // read the bytes back; false = send STOP at the end
    int r = i2c_read_blocking(IMU_I2C, MPU_ADDR, out, len, false);

    // success only if every byte arrived
    return r == len;
}

// sets up I2C and the IMU; returns true if the IMU answered
static bool imu_init(void) {

    // start I2C0 at 400 kHz 
    i2c_init(IMU_I2C, 400 * 1000);

    // give GP12 to the I2C hardware as SDA
    gpio_set_function(PIN_SDA, GPIO_FUNC_I2C);

    // give GP13 to the I2C hardware as SCL
    gpio_set_function(PIN_SCL, GPIO_FUNC_I2C);

    // weak internal pull-ups as a backup 
    gpio_pull_up(PIN_SDA);

    // same for the clock line
    gpio_pull_up(PIN_SCL);

    // place to store the ID byte
    uint8_t id = 0;

    // ask the IMU for its ID; fail if it doesn't answer
    if (!imu_read(REG_WHO_AM_I, &id, 1)) return false;

    // DEBUG: print the ID so clones 
    printf("IMU WHO_AM_I = 0x%02X\n", id);

    // wake the IMU up 
    imu_write(REG_PWR_MGMT_1, 0x00);

    // give it time to wake
    sleep_ms(50);

    // low-pass filter ~44 Hz: smooths vibration noise
    imu_write(REG_CONFIG, 0x03);

    // gyro range +/-2000 deg/s: a fast bowling swing stays well inside this
    imu_write(REG_GYRO_CFG, 0x18);

    // accel range +/-8 g
    imu_write(REG_ACCEL_CFG, 0x10);

    // imu is ready
    return true;
}

// reads one sample and converts it to real units; returns true if it worked
static bool imu_sample(void) {

    // buffer for the 14 data bytes
    uint8_t b[14];

    // burst-read all of them starting at ACCEL_XOUT_H; stop on failure
    if (!imu_read(REG_DATA, b, 14)) return false;

    // each value is 2 bytes, high byte first, signed: combine them
    for (int i = 0; i < 3; i++) {

        // accel x,y,z in bytes 0-5 -> convert counts to g
        accel[i] = (int16_t)((b[2 * i] << 8) | b[2 * i + 1]) / ACCEL_LSB_G;

        // gyro ,y,z in bytes 8-13 -> convert to deg/s and remove the still offset
        gyro[i] = (int16_t)((b[8 + 2 * i] << 8) | b[9 + 2 * i]) / GYRO_LSB_DPS - gyro_bias[i];
    }

    // sample is good
    return true;
}

// measures the gyro's resting offset: the pad must be lying still. 
static void imu_calibrate(void) {

    // up to 3 tries of 2 secs each 
    for (int attempt = 0; attempt < 3; attempt++) {

        // running sums, and the smallest/largest reading on each axis
        float sum[3] = { 0, 0, 0 }, lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };

        // start from zero offsets so the raw values are summed
        memset(gyro_bias, 0, sizeof gyro_bias);

        // take 200 samples (2 secs)
        for (int n = 0; n < 200; n++) {

            // read one sample (gyro[] holds raw deg/s)
            imu_sample();

            // add each axis to its sum and track its range
            for (int i = 0; i < 3; i++) { sum[i] += gyro[i]; if (gyro[i] < lo[i]) lo[i] = gyro[i]; if (gyro[i] > hi[i]) hi[i] = gyro[i]; }

            // on-board LED: stays on while the board has power
            if (n == 0) cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);

            // wait 10 ms between samples
            sleep_ms(10);
        }

        // still = no axis wandered more than 4 deg/s during the 2 s (only sensor noise)
        bool still = (hi[0] - lo[0] < 4.0f) && (hi[1] - lo[1] < 4.0f) && (hi[2] - lo[2] < 4.0f);

        // average = offset to subtract from every future reading
        for (int i = 0; i < 3; i++) gyro_bias[i] = sum[i] / 200.0f;

        // DEBUG: show the offsets on the serial monitor
        printf("gyro offsets: %.2f %.2f %.2f deg/s (%s)\n", gyro_bias[0], gyro_bias[1], gyro_bias[2], still ? "still: accepted" : "moved: trying again");

        // good measurement: done
        if (still) return;
    }
}

// ====================== GYRO ZERO KEPT CORRECT AUTOMATICALLY (IMU only) ===================================
// a gyro never reads exactly 0 when still, and its error changes as it warms up. Whenever the pad is steady
// for half a second with a constant, modest gyro reading, that reading can only be error, so it becomes the
// new zero. A real wrist turn speeds up and slows down, so it is never mistaken for error.
// samples in the window (50 = 0.5 s)
#define ZW 50

// last ZW corrected gyro readings and how much the accelerometer jiggled for each
static float zw_g[ZW][3], zw_d[ZW];

// next slot and how many slots are filled
static int zw_i = 0, zw_n = 0;

// smoothed accelerometer reading
static float zw_acc[3] = { 0.0f, 0.0f, 1.0f };

// how much the accelerometer differs from its smoothed value this sample (g)
static float acc_dev = 0.0f;

// runs every sample right after the IMU is read
static void gyro_zero_update(void) {

    // compare the accelerometer with its smoothed value: big difference = the pad is moving
    acc_dev = 0.0f;

    // each axis
    for (int i = 0; i < 3; i++) { zw_acc[i] += 0.1f * (accel[i] - zw_acc[i]); float d = fabsf(accel[i] - zw_acc[i]); if (d > acc_dev) acc_dev = d; }

    // remember this sample
    for (int i = 0; i < 3; i++) zw_g[zw_i][i] = gyro[i];

    // and its jiggle
    zw_d[zw_i] = acc_dev;

    // next slot (wrap around)
    zw_i = (zw_i + 1) % ZW;

    // count filled slots
    if (zw_n < ZW) zw_n++;

    // need a full half second
    if (zw_n < ZW) return;

    // the pad must have been steady the whole time
    for (int k = 0; k < ZW; k++) if (zw_d[k] > 0.04f) return;

    // average and spread of each gyro axis over the window
    float mean[3];

    // each axis
    for (int i = 0; i < 3; i++) {

        // average
        float m = 0.0f; for (int k = 0; k < ZW; k++) m += zw_g[k][i]; m /= ZW;

        // spread (variance)
        float v = 0.0f; for (int k = 0; k < ZW; k++) { float e = zw_g[k][i] - m; v += e * e; } v /= ZW;

        // a changing reading (spread over 2.5 deg/s) or a fast one (over 25 deg/s) is real motion: not error
        if (v > 2.5f * 2.5f || fabsf(m) > 25.0f) return;

        // keep the average
        mean[i] = m;
    }

    // steady and constant: that reading is the gyro's error, so move the zero by it
    for (int i = 0; i < 3; i++) gyro_bias[i] += mean[i];

    // start a fresh window
    zw_n = 0;
}

// ====================== PAD ORIENTATION (sensor: gyro + gravity; Mahony filter) ===================================

// the pad's 3-D orientation as a quaternion (w, x, y, z): turns the IMU's axes into room axes
static float qo[4] = { 1.0f, 0.0f, 0.0f, 0.0f };

// slowly built-up tilt error (fine-tunes the gyro's zero on the axes gravity can see)
static float q_eint[3] = { 0.0f, 0.0f, 0.0f };

// samples since start-up (the filter locks on faster for the first 2s)
static int q_n = 0;

// quaternion product o = a x b
static void q_mul(const float *a, const float *b, float *o) {

    // w part
    o[0] = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];

    // x part
    o[1] = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];

    // y part
    o[2] = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1];

    // z part
    o[3] = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0];
}

// rotates vector v by quaternion q (IMU axes -> room axes): o = q v q*
static void q_rot(const float *q, const float *v, float *o) {

    // v as a quaternion with no turn part
    float p[4] = { 0.0f, v[0], v[1], v[2] }, t[4], r[4];

    // conjugate of q
    float qc[4] = { q[0], -q[1], -q[2], -q[3] };

    // q x v
    q_mul(q, p, t);

    // (q x v) x q*
    q_mul(t, qc, r);

    // vector part is the answer
    o[0] = r[1]; o[1] = r[2]; o[2] = r[3];
}

// runs every sample: updates the pad's orientation from the gyro, corrected by gravity 
static void attitude_update(void) {

    // gyro in rad/s
    float w[3] = { gyro[0] * 0.0174533f, gyro[1] * 0.0174533f, gyro[2] * 0.0174533f };

    // the pad is still (steady accelerometer, gyro under 3 deg/s): nothing is turning, so no rotation
    if (acc_dev < 0.02f && sqrtf(dot3(gyro, gyro)) < 3.0f) { w[0] = 0.0f; w[1] = 0.0f; w[2] = 0.0f; }

    // strength of the accelerometer reading (1 g = just gravity)
    float an = sqrtf(dot3(accel, accel));

    // just regular gravity can be trusted 
    if (fabsf(an - 1.0f) < 0.1f) {

        // where the filter thinks "up" is, in the IMU's own axes
        float v[3] = { 2.0f * (qo[1] * qo[3] - qo[0] * qo[2]), 2.0f * (qo[2] * qo[3] + qo[0] * qo[1]), qo[0] * qo[0] - qo[1] * qo[1] - qo[2] * qo[2] + qo[3] * qo[3] };

        // where the accelerometer says "up" is
        float a[3] = { accel[0] / an, accel[1] / an, accel[2] / an };

        // the difference between the two
        float e[3]; cross3(a, v, e);

        // build up the slow part
        for (int i = 0; i < 3; i++) q_eint[i] += e[i] * DT_S;

        // correction strength: strong for the first 2 s, gentle after 
        float kp = (q_n < 200) ? 5.0f : 1.0f;

        // nudge the turn rate toward gravity
        for (int i = 0; i < 3; i++) w[i] += kp * e[i] + 0.02f * q_eint[i];
    }

    // turn the orientation by this sample's rotation: q += 0.5 x q x (0, w) x dt
    float qw[4] = { 0.0f, w[0], w[1], w[2] }, dq[4]; q_mul(qo, qw, dq);

    // add it
    for (int i = 0; i < 4; i++) qo[i] += 0.5f * dq[i] * DT_S;

    // keep it a unit quaternion
    float m = sqrtf(qo[0] * qo[0] + qo[1] * qo[1] + qo[2] * qo[2] + qo[3] * qo[3]); for (int i = 0; i < 4; i++) qo[i] /= m;

    // count samples
    if (q_n < 1000000) q_n++;
}

// ====================== WRIST TURN = TWIST ABOUT THE FOREARM ===================================

// the "marker" = the pad's orientation when the grip was pressed (palm up = 0 deg)
static float q_mark[4] = { 1.0f, 0.0f, 0.0f, 0.0f };

// 1 once a marker exists
static bool mark_ok = false;

// samples left in the 1 s "show 0" period after a grip press
static int mark_hold = 0;

// sets the marker to the pad's orientation right now
static void wrist_mark_now(void) {

    // copy the current orientation
    for (int i = 0; i < 4; i++) q_mark[i] = qo[i];

    // there is a marker now
    mark_ok = true;
}

// how far (deg) the pad is twisted about the forearm compared with the marker; 0 = same as the marker
static float wrist_twist(void) {

    // rotation from the marker to now, in the IMU's own axes: r = conj(marker) x now
    float c[4] = { q_mark[0], -q_mark[1], -q_mark[2], -q_mark[3] }, r[4]; q_mul(c, qo, r);

    // the part of that rotation about the forearm axis (swing-twist split)
    float p = r[1] * ax_A[0] + r[2] * ax_A[1] + r[3] * ax_A[2];

    // twist angle in degrees (-180 to 180)
    float t = 2.0f * atan2f(p, r[0]) * 57.2958f;

    // put it in -180 to 180
    while (t > 180.0f) t -= 360.0f;

    // same for the other end
    while (t < -180.0f) t += 360.0f;

    // done
    return t;
}

// ====================== GRIP BUTTON ===================================
// reads the grip button with debounce (2 matching samples = 20 ms)

static void grip_update(void) {

    // button pulls the pin to 0 V when pressed 
    bool raw = !gpio_get(PIN_GRIP);

    // if the raw reading agrees with the accepted state, reset the counter
    if (raw == grip) { grip_count = 0; return; }

    // otherwise count how long it has disagreed; accept after 2 samples
    if (++grip_count >= 2) { grip = raw; grip_count = 0; }
}

// ====================== CALIBRATION (poses + practice swing) ===================================

// start calibration from step 1 
static void cal_start(void) {

    // back to step 1
    state = ST_CAL_DOWN;

    // no pose capture running
    capturing = false;

    // clear any old message
    cal_msg = 0;

    // not calibrated until all 3 steps pass
    cal_done = false;

    // stop orientation tracking until the new axes are known
    orient_on = false;

    // arm and wrist angles back to zero
    arm_angle = 0; wrist_turn = 0; mark_ok = false; mark_hold = 0;
}

// begins capturing a pose (needs 0.5 s of steady samples, small fidgets allowed)
static void pose_capture_begin(void) {

    // capture is running
    capturing = true;

    // no samples yet
    cap_n = 0;

    // clear the running sum
    for (int i = 0; i < 3; i++) cap_sum[i] = 0.0f;

    // remember which way is "up" right now as the reference position
    for (int i = 0; i < 3; i++) cap_ref[i] = accel[i];

    // keep only the direction
    norm3(cap_ref);

    // nothing looked at yet
    cap_tries = 0;

    // not far from the start
    cap_far = 0;
}

// adds one sample to the pose capture: 1 = finished, 0 = keep going, -1 = player moved too drastically
static int pose_capture_step(void) {

    // count every sample looked at
    cap_tries++;

    // copy of the accelerometer reading
    float a[3] = { accel[0], accel[1], accel[2] };

    // strength of the reading in g (about 1)
    float mag = sqrtf(dot3(a, a));

    // direction only
    norm3(a);

    // how far the arm has tilted from where the capture started (deg)
    float drift = acosf(clampf(dot3(a, cap_ref), -1.0f, 1.0f)) * 57.2958f;

    // far away for this sample -> count it, otherwise reset the count
    cap_far = (drift > CAL_MAX_DRIFT_DEG) ? cap_far + 1 : 0;

    // far away for 0.3 s in a row = the player really changed position -> restart this step
    if (cap_far >= 30) return -1;

    // took too long without enough steady samples -> restart this step
    if (cap_tries >= CAL_MAX_SAMPLES) return -1;

    // shaky sample (fast spin, a jolt, or tilted away) -> skip it, don't fail
    if (sqrtf(dot3(gyro, gyro)) > CAL_FIDGET_DPS || mag < 0.8f || mag > 1.2f || drift > CAL_MAX_DRIFT_DEG) return 0;

    // steady enough: add this accelerometer reading (it mostly sees gravity = "up")
    for (int i = 0; i < 3; i++) cap_sum[i] += accel[i];

    // 50 steady samples (0.5 s of steady time) is enough
    return (++cap_n >= 50) ? 1 : 0;
}

// builds the three swing axes from the two poses; false if the poses don't make sense
static bool cal_build_axes(void) {

    // angle between "up" in pose 1 and pose 2 (should be about 90 degrees)
    cal_angle = acosf(clampf(dot3(up1, up2), -1.0f, 1.0f)) * 57.2958f;

    // much less or much more than 90 means the poses weren't followed
    if (cal_angle < 50.0f || cal_angle > 130.0f) return false;

    // swing axis = up2 x up1: raising the arm forward is a positive turn about it
    cross3(up2, up1, ax_L);

    // make it length 1 (fails only if the poses were identical)
    if (!norm3(ax_L)) return false;

    // arm axis = "down" in pose 1 (the arm hung straight down), minus any part along ax_L
    for (int i = 0; i < 3; i++) ax_A[i] = -up1[i] + dot3(up1, ax_L) * ax_L[i];

    // make it length 1
    if (!norm3(ax_A)) return false;

    // third axis completes the set (points forward when the arm hangs down)
    cross3(ax_L, ax_A, ax_N);

    // DEBUG: print the axes for the serial monitor
    printf("cal: angle %.0f deg, L=(%.2f %.2f %.2f) A=(%.2f %.2f %.2f)\n", cal_angle, ax_L[0], ax_L[1], ax_L[2], ax_A[0], ax_A[1], ax_A[2]);

    // all good
    return true;
}

// runs one calibration sample; 'pressed' is true on the sample the grip was first pressed
static void calibration_update(bool pressed) {

    // steps 1 and 2: wait for a grip press, then capture a still pose
    if (state == ST_CAL_DOWN || state == ST_CAL_FRONT) {
        
        // not capturing yet: a grip press starts the capture
        if (!capturing) { if (pressed) pose_capture_begin(); return; }

        // add this sample to the capture
        int r = pose_capture_step();

        // the player moved: cancel and ask them to try that pose again
        if (r < 0) { capturing = false; cal_msg = 1; return; }

        // not enough samples yet
        if (r == 0) return;

        // capture finished
        capturing = false;

        // step 1 fills up1, step 2 fills up2
        float *dst = (state == ST_CAL_DOWN) ? up1 : up2;

        // average of the captured samples
        for (int i = 0; i < 3; i++) dst[i] = cap_sum[i] / cap_n;

        // keep only the direction
        norm3(dst);

        // after step 1, go to step 2
        if (state == ST_CAL_DOWN) { state = ST_CAL_FRONT; cal_msg = 0; return; }

        // after step 2, build the axes; if the poses were wrong, start over
        if (!cal_build_axes()) { state = ST_CAL_DOWN; cal_msg = 2; return; }

        // poses good: on to the practice swing
        state = ST_CAL_SWING;

        // the arm is straight out in front right now (90 deg) with the wrist at its zero position
        arm_angle = 90.0f; wrist_turn = 0.0f; prev_wL = 0.0f;

        // from now on the arm and wrist angles are tracked from the IMU continuously
        orient_on = true;

        // this pose is palm up: it is the first wrist marker (0 deg)
        wrist_mark_now();

        // practice swing not started yet
        pr_started = false;

        // clear the message
        cal_msg = 0;

        // done for this sample
        return;
    }

    // step 3: nothing happens until the grip is pressed
    if (!pr_started) {

        // grip pressed with the arm hanging down: start measuring from angle 0
        if (pressed) { pr_started = true; pr_ang = 0; pr_num = 0; pr_den = 0; pr_count = 0; }

        return;
    }

    // grip still held: keep measuring the swing
    if (grip) {

        // spin speed about the swing axis (deg/s)
        float wl = dot3(gyro, ax_L);

        // add it up to get the arm angle
        pr_ang += wl * DT_S;

        // same spin speed in radians per second
        float w = wl * 0.0174533f;

        // only use samples where the arm is moving well (> ~70 deg/s), slow ones are noisy
        if (fabsf(w) > 1.2f) {

            // accelerometer reading along the arm toward the shoulder (in g)
            float m = -dot3(accel, ax_A);

            // a pendulum feels cos(angle) g of gravity plus omega^2 x r / g pulling up the arm
            float c = cosf(pr_ang * 0.0174533f);

            // least-squares fit of (m - c) = r x omega^2 / g: add this sample's share
            pr_num += (m - c) * w * w;

            // and its share of the denominator
            pr_den += w * w * w * w;

            // count the sample
            pr_count++;
        }

        return;
    }

    // grip let go: enough good samples -> arm length = g x sum / sum (in meters)
    if (pr_count >= 15 && pr_den > 0.0f) { arm_m = clampf(9.81f * pr_num / pr_den, ARM_MIN_M, ARM_MAX_M); cal_msg = 4; }

    // not enough -> keep the default arm length and say so
    else { arm_m = ARM_DEFAULT_M; cal_msg = 3; }

    // DEBUG: report it
    printf("cal: arm length %.2f m from %d samples\n", arm_m, pr_count);

    // calibration complete
    cal_done = true;

    // ready to bowl
    state = ST_IDLE;
}

// ====================== IMU-ONLY ARM + WRIST ANGLES (gyro for speed, gravity to stop drift) ==============================

// wraps an angle difference into -180 to +180 degs
static float wrap180(float d) {

    // bring it down if too big
    while (d > 180.0f) d -= 360.0f;

    // bring it up if too small
    while (d < -180.0f) d += 360.0f;

    return d;
}

// updates the arm angle from the IMU every sample (gyro for speed, gravity to stop drift)
static void orient_update(void) {

    // wrist turn to allow for: only while the grip is held (it starts at 0 on each press), otherwise none
    float roll = (grip && state >= ST_READY && state <= ST_FORWARD) ? wrist_turn : 0.0f;

    // cosine of that wrist turn
    float cp = cosf(roll * 0.0174533f);

    // sine of that wrist turn
    float sp = sinf(roll * 0.0174533f);

    // the swing axis and forward axis, turned with the wrist (twisting the wrist turns the IMU too)
    float Lr[3], Nr[3];

    // build both turned axes
    for (int i = 0; i < 3; i++) { Lr[i] = ax_L[i] * cp + ax_N[i] * sp; Nr[i] = ax_N[i] * cp - ax_L[i] * sp; }

    // spin speed about the swing axis (deg/s): + forward, - backward
    w_L = dot3(gyro, Lr);

    // spin speed about the arm (deg/s): wrist twist
    w_A = dot3(gyro, ax_A);

    // spin speed about the third axis (deg/s): swinging off to the side
    w_N = dot3(gyro, Nr);

    // gyro step: add speed x time, kept in -180 to 180
    if (fabsf(w_L) > GYRO_DEADBAND) arm_angle = wrap180(arm_angle + w_L * DT_S);

    // swing speed in rad/s
    float om = w_L * 0.0174533f;

    // swing acceleration in rad/s^2 
    float al = (w_L - prev_wL) * 0.0174533f / DT_S;

    // remember the speed for next time
    prev_wL = w_L;

    // gravity along the arm, with the swing's centrifugal pull (omega^2 x r) removed (in g)
    float c = -dot3(accel, ax_A) - om * om * arm_m / 9.81f;

    // gravity along the forward axis, with the swing's speed-up/slow-down push removed (in g)
    float s = dot3(accel, Nr) - al * arm_m / 9.81f;

    // gravity along the swing axis 
    float l = dot3(accel, Lr);

    // what is left should be reg gravity (1 g); if not, this sample is too jerky to trust
    if (fabsf(sqrtf(c * c + s * s + l * l) - 1.0f) > 0.15f) return;

    // arm angle that gravity says we are at (deg)
    float tha = atan2f(s, c) * 57.2958f;

    // nudge the gyro angle a little toward it (removes drift without adding jitter)
    arm_angle += K_ARM * wrap180(tha - arm_angle);

    // always keep it in -180 to 180 
    arm_angle = wrap180(arm_angle);
}

// ============================== BOWLING PHYSICS (runs on core 1) ===================================

// lane coordinates: x = sideways (m, + = bowler's right), y = down the lane from the foul line (m), z = up (m)

// gravity (m/s^2)
#define PH_G          9.81f

// foul line to the center of the head pin (60 ft)
#define LANE_LEN      18.288f

// half the lane width (lane is 41.5 in = 1.054 m wide, 39 boards)
#define LANE_HW       0.52705f

// width of one board (m)
#define BOARD_W       (2.0f * LANE_HW / 39.0f)

// width of each gutter (m)
#define GUTTER_W      0.235f

// side walls (kickbacks) beside the pin deck: lane half width + gutter
#define KICK_X        (LANE_HW + GUTTER_W)

// end of the pin deck (head pin to the pit edge is about 0.87 m)
#define DECK_END      (LANE_LEN + 0.868f)


// length of the oil pattern (40 ft)
#define OIL_LEN       12.19f

// friction on the oil in the middle boards (slippery)
#define MU_OIL        0.03f

// extra oil friction on the outside boards (the outside is drier on a house pattern)
#define MU_OIL_EDGE   0.04f

// friction on the dry back end of the lane (where the ball hooks)
#define MU_DRY        0.20f

// friction between pins and the pin deck
#define MU_PIN_DECK   0.40f


// ball radius (regulation 8.5 in diameter -> 4.25 in radius)
#define BALL_R        0.10795f

// ball mass (15 lb)
#define BALL_M        6.80f

// ball moment of inertia = mass x radius of gyration^2 (RG 2.5 in)
#define BALL_I        (BALL_M * 0.0635f * 0.0635f)


// pin mass (3 lb 6 oz)
#define PIN_M         1.53f

// pin height (15 in)
#define PIN_H         0.381f

// pin center of gravity height above its base
#define PIN_CG        0.149f

// pin moment of inertia about a sideways axis through its center of gravity
#define PIN_I         0.0193f

// radius of the pin's base (it tips over once its center of gravity passes this edge)
#define PIN_RB        0.0254f

// widest pin radius (4.766 in diameter at the belly): leaves 7.234 in between adjacent pins, less than the 8.5 in ball
#define PIN_RC        0.06053f


// contact stiffness for hits (N/m): how hard objects push apart when they overlap
#define K_HIT         2.0e6f

// contact stiffness for the floor (N/m)
#define K_FLOOR       3.0e5f

// damping of ball/pin hits (0.12 -> pins bounce back with about 70% of their impact speed)
#define ZETA_HIT      0.12f

// floor contact damping ratio (stops pins bouncing on the deck)
#define ZETA_FLOOR    0.6f

// friction between two pins, and between ball and pin 
#define MU_HIT        0.05f


// time step while only the ball moves (1 ms)
#define DT_LANE       0.001f

// time step once the ball is near the pins (0.2 ms: since collisions last a few ms)
#define DT_PINS       0.0002f

// recorded frames: one every 20 ms of game time (50 frames per second)
#define FRAME_DT      0.02f

// most frames kept (8s)
#define MAX_FRAMES    400

// what the release logic gives to physics calculator
typedef struct {

    // start position across the lane at the foul line (m)
    float x0;

    // launch direction (deg): 0 = straight down the lane, + = toward the right
    float angle_deg;

    // ball speed at release (m/s)
    float speed;

    // revolutions per minute of the ball
    float rev_rpm;

    // axis rotation (deg): 0 = pure forward roll, 90 = pure side spin
    float axis_deg;

    // which way the side spin hooks: -1 = toward the left (right-hander), +1 = toward the right
    int hook_dir;

    // loft: how far past the foul line the ball first touches the lane (m)
    float y0;

    // pins on the deck for this ball 
    int rack;
} launch_t;

// one recorded ball frame 
typedef struct {

    // ball center x, y, z (mm)
    int16_t x, y, z;

    // ball speed (cm/s)
    int16_t v;

    // motion phase: 0 skid, 1 hook, 2 roll, 3 gutter
    uint8_t ph;
} ball_frame_t;

// one recorded pin frame
typedef struct {

    // base of the pin x, y, z (mm); z = -999 means the pin fell into the pit
    int16_t x, y, z;

    // tilt from upright (0.1 deg units) and direction it leans (deg)
    int16_t tilt, dir;
} pin_frame_t;

// one pin in the simulation
typedef struct {

    // center of gravity position (m)
    float c[3];

    // velocity of the center of gravity (m/s)
    float v[3];

    // unit vector from base to head (the pin's axis)
    float a[3];

    // spin rate (rad/s), sideways tumbling 
    float w[3];

    // force and torque collected this step
    float f[3], t[3];

    // 1 = moving (simulated), 0 = standing still (not simulated until hit)
    int awake;

    // 1 = fell into the pit 
    int gone;

    // how long it has been almost still (s), to put it back to sleep
    float still;
} pin_t;

// the 10 pins: x (m) and distance past the head pin (m); 12 in apart in a triangle
static const float PIN_SPOT[10][2] = {

    // 1 (head pin)
    { 0.0f, 0.0f },

    // 2 and 3
    { -0.1524f, 0.2640f }, { 0.1524f, 0.2640f },

    // 4, 5 and 6
    { -0.3048f, 0.5280f }, { 0.0f, 0.5280f }, { 0.3048f, 0.5280f },

    // 7, 8, 9 and 10
    { -0.4572f, 0.7920f }, { -0.1524f, 0.7920f }, { 0.1524f, 0.7920f }, { 0.4572f, 0.7920f }
};

// recorded replay frames (written by core 1, read by core 0)
static ball_frame_t fr_ball[MAX_FRAMES];

// recorded pin frames for each replay frame
static pin_frame_t fr_pin[MAX_FRAMES][10];

// 1 if this frame has pin data (pins only move after the ball arrives)
static uint8_t fr_has_pins[MAX_FRAMES];

// number of frames finished so far 
static volatile int sim_frames = 0;

// 1 once the whole throw has been simulated
static volatile int sim_done = 0;

// result: bit n set = pin n+1 still standing at the end
static volatile int res_standing = 0;

// result: ball position across the lane when it reached the head pin (m)
static volatile float res_entry_x = 0.0f;

// result: angle the ball was travelling at the head pin (deg, + = toward the right)
static volatile float res_entry_ang = 0.0f;

// result: ball speed arriving at the pins (m/s)
static volatile float res_entry_v = 0.0f;

// result: 1 if the ball went into the gutter
static volatile int res_gutter = 0;

// result: distance down the lane where the ball started to hook (m)
static volatile float res_hook_y = 0.0f;

// result: how many boards the ball curved back from its furthest-out point to the pins
static volatile float res_hook_boards = 0.0f;

// result: board where the ball was furthest out (the breakpoint), counted from the bowler's side
static volatile float res_break_x = 0.0f;

// ball state in the simulation
static float bx, by, bz, bvx, bvy, bw[3];

// 1 = in the gutter, 1 = gone into the pit
static int b_gutter, b_gone;

// all 10 pins
static pin_t pins[10];

// small vector helpers -----------------------------------------------------
// a = b - c (3-D)
static void v_sub(float *a, const float *b, const float *c) { a[0] = b[0] - c[0]; a[1] = b[1] - c[1]; a[2] = b[2] - c[2]; }

// dot product (3-D)
static float v_dot(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// o = a x b (3-D cross product)
static void v_cross(float *o, const float *a, const float *b) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }

// scales v to length 1 
static void v_norm(float *v) { float m = sqrtf(v_dot(v, v)); if (m > 1e-9f) { v[0] /= m; v[1] /= m; v[2] /= m; } }

// friction under the ball at (x, y): oily front, dry back end, pin deck
static float lane_mu(float x, float y) {

    // pin deck and dry back end
    if (y > OIL_LEN + 1.2f) return MU_DRY;

    // oil: slippery in the middle, a little drier toward the edges
    float u = x / LANE_HW;

    // oil friction for this board
    float mo = MU_OIL + MU_OIL_EDGE * u * u;

    // fully on the oil
    if (y < OIL_LEN) return mo;

    // the last 1.2 m of the pattern blends from oily to dry
    return mo + (MU_DRY - mo) * (y - OIL_LEN) / 1.2f;
}

// closest points between segment p1-q1 and segment p2-q2; returns squared distance
static float seg_seg(const float *p1, const float *q1, const float *p2, const float *q2, float *c1, float *c2) {

    // directions of both segments and the gap between their starts
    float d1[3], d2[3], r[3];

    // fill them in
    v_sub(d1, q1, p1); v_sub(d2, q2, p2); v_sub(r, p1, p2);

    // squared lengths and cross terms
    float a = v_dot(d1, d1), e = v_dot(d2, d2), f = v_dot(d2, r), c = v_dot(d1, r), b = v_dot(d1, d2);

    // denominator (0 when the segments are parallel)
    float den = a * e - b * b;

    // best point along segment 1 (0..1)
    float s = (den > 1e-9f) ? (b * f - c * e) / den : 0.0f;

    // keep it on the segment
    s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);

    // best point along segment 2 for that s
    float t = (b * s + f) / e;

    // past the start of segment 2: clamp and redo s
    if (t < 0.0f) { t = 0.0f; s = -c / a; s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s); }

    // past the end of segment 2: clamp and redo s
    else if (t > 1.0f) { t = 1.0f; s = (b - c) / a; s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s); }

    // the two closest points
    for (int i = 0; i < 3; i++) { c1[i] = p1[i] + d1[i] * s; c2[i] = p2[i] + d2[i] * t; }

    // squared distance between them
    float g[3]; v_sub(g, c1, c2); return v_dot(g, g);
}

// closest point on segment p-q to point x; returns squared distance
static float pt_seg(const float *p, const float *q, const float *x, float *c) {

    // segment direction and the gap from its start to the point
    float d[3], r[3]; v_sub(d, q, p); v_sub(r, x, p);

    // how far along the segment the closest point is (0..1)
    float t = v_dot(r, d) / v_dot(d, d);

    // keep it on the segment
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);

    // the closest point
    for (int i = 0; i < 3; i++) c[i] = p[i] + d[i] * t;

    // squared distance to it
    float g[3]; v_sub(g, x, c); return v_dot(g, g);
}

// point on pin p's axis, s meters above its base
static void pin_point(const pin_t *p, float s, float *o) {

    // base = center of gravity minus PIN_CG along the axis; then go s up the axis
    for (int i = 0; i < 3; i++) o[i] = p->c[i] + (s - PIN_CG) * p->a[i];
}

// regulation pin outline: height above the base (m) and radius there (m)
static const float PIN_PROF[11][2] = {

    // base (2.03 in wide), widening toward the belly
    { 0.000f, 0.0258f }, { 0.020f, 0.0360f }, { 0.060f, 0.0520f },

    // belly: widest point, 4.766 in diameter, 4.5 in up
    { 0.114f, 0.06053f },

    // narrowing to the neck (1.8 in wide, about 10 in up)
    { 0.170f, 0.0540f }, { 0.220f, 0.0360f }, { 0.255f, 0.0230f },

    // head (2.5 in wide) and the rounded top
    { 0.290f, 0.0260f }, { 0.330f, 0.0320f }, { 0.365f, 0.0260f }, { 0.381f, 0.0050f }
};

// pin radius (m) at height s above its base, read off the outline above
static float pin_radius(float s) {

    // below the base or above the top: nothing there
    if (s <= 0.0f) return PIN_PROF[0][1];

    // find the two outline points either side of s and blend between them
    for (int i = 1; i < 11; i++) if (s <= PIN_PROF[i][0]) { float u = (s - PIN_PROF[i - 1][0]) / (PIN_PROF[i][0] - PIN_PROF[i - 1][0]); return PIN_PROF[i - 1][1] + u * (PIN_PROF[i][1] - PIN_PROF[i - 1][1]); }

    // above the top
    return PIN_PROF[10][1];
}

// height above pin p's base of a point q that lies on its axis
static float pin_height_of(const pin_t *p, const float *q) {

    // base point
    float b[3]; for (int i = 0; i < 3; i++) b[i] = p->c[i] - PIN_CG * p->a[i];

    // distance from the base along the axis
    float d[3]; v_sub(d, q, b); return v_dot(d, p->a);
}

// the pin split into 4 sections for collisions (heights above the base, m): base flare, belly, taper, neck + head
static const float PIN_SEC[5] = { 0.0f, 0.060f, 0.180f, 0.250f, 0.381f };

// widest radius in each section (for a "too far to touch" check)
static const float PIN_SEC_R[4] = { 0.0520f, 0.06053f, 0.0540f, 0.0320f };

// half the length of each section (m)
static const float PIN_SEC_H[4] = { 0.030f, 0.060f, 0.035f, 0.0655f };

// each pin's section end points and section middles, worked out once per step (saves for repeat math)
static float sec_pt[10][5][3], sec_mid[10][4][3];

// velocity of a point on pin p (moving + tumbling)
static void pin_vel_at(const pin_t *p, const float *pt, float *o) {

    // lever arm from the center of gravity
    float r[3]; v_sub(r, pt, p->c);

    // tumbling part: w x r
    v_cross(o, p->w, r);

    // plus the straight-line part
    for (int i = 0; i < 3; i++) o[i] += p->v[i];
}

// adds force F acting at point pt to pin p (and the twisting effect it causes)
static void pin_push(pin_t *p, const float *pt, const float *F) {

    // lever arm from the center of gravity
    float r[3], tq[3]; v_sub(r, pt, p->c);

    // torque = r x F
    v_cross(tq, r, F);

    // collect force and torque
    for (int i = 0; i < 3; i++) { p->f[i] += F[i]; p->t[i] += tq[i]; }
}

// contact force between two touching objects: spring push + damping + sliding friction
// n = unit normal (pointing toward object A), pen = overlap (m), vrel = velocity of A minus B at the contact
static void contact_force(const float *n, float pen, const float *vrel, float k, float zeta, float mred, float mu, float *F) {

    // speed of approach along the normal (negative = closing)
    float vn = v_dot(vrel, n);

    // spring + damper push along the normal 
    float fn = k * pen - 2.0f * zeta * sqrtf(k * mred) * vn;

    // no pulling
    if (fn < 0.0f) fn = 0.0f;

    // sliding velocity across the contact
    float vt[3]; for (int i = 0; i < 3; i++) vt[i] = vrel[i] - vn * n[i];

    // its size
    float vts = sqrtf(v_dot(vt, vt));

    // friction opposes sliding, up to mu x normal force (smoothed near zero speed)
    float ft = mu * fn / (vts > 0.05f ? vts : 0.05f);

    // total force on A
    for (int i = 0; i < 3; i++) F[i] = fn * n[i] - ft * vt[i];
}

// sets up a fresh rack and the ball at release
static void sim_reset(const launch_t *L) {

    // ball on the lane at the foul line
    // ball lands on the lane after its loft 
    by = L->y0; bx = L->x0 + tanf(L->angle_deg * 0.0174533f) * L->y0; bz = BALL_R;

    // launch direction in radians
    float ang = L->angle_deg * 0.0174533f;

    // velocity split into sideways and down-lane parts
    bvx = L->speed * sinf(ang); bvy = L->speed * cosf(ang);

    // spin in rad/s
    float rw = L->rev_rpm * 0.10472f;

    // axis rotation in radians
    float ar = L->axis_deg * 0.0174533f;

    // forward-roll part of the spin: about the axis at right angles to the ball's own direction of travel
    // (so a ball with no side spin rolls in a perfectly straight line, whatever angle it is thrown at)
    bw[0] = -rw * cosf(ar) * cosf(ang);

    // forward roll, sideways part
    bw[1] = rw * cosf(ar) * sinf(ang);

    // side-spin part: about the direction of travel; its sign decides which way it hooks
    bw[0] += (float)L->hook_dir * rw * sinf(ar) * sinf(ang);

    // side spin, down-lane part
    bw[1] += (float)L->hook_dir * rw * sinf(ar) * cosf(ang);

    // no spin about the vertical axis in this model
    bw[2] = 0.0f;

    // not in the gutter or pit
    b_gutter = 0; b_gone = 0;

    // every pin of the rack standing on its own spot, "asleep" (a spare ball = only the pins left standing)
    for (int k = 0; k < 10; k++) {

        // clear everything
        memset(&pins[k], 0, sizeof(pin_t));

        // center of gravity above the spot
        pins[k].c[0] = PIN_SPOT[k][0]; pins[k].c[1] = LANE_LEN + PIN_SPOT[k][1]; pins[k].c[2] = PIN_CG;

        // standing straight up
        pins[k].a[2] = 1.0f;

        // not part of this rack (knocked down by the first ball and swept away): out of play
        if (!(L->rack & (1 << k))) pins[k].gone = 1;
    }
}

// one ball step on the lane: friction between ball and lane (skid -> hook -> roll)
static int ball_lane_step(float dt) {

    // into the gutter once the ball's center goes past the lane edge (before the pit)
    if (!b_gutter && fabsf(bx) > LANE_HW && by < DECK_END) { b_gutter = 1; bvx = 0.0f; bx = (bx > 0 ? 1.0f : -1.0f) * (LANE_HW + 0.5f * GUTTER_W); bz = BALL_R - 0.06f; }

    // gutter ball: just rolls straight along the gutter
    if (b_gutter) { by += bvy * dt; return 3; }

    // friction here
    float mu = lane_mu(bx, by);

    // speed of the ball's contact point over the lane (slip): sideways and forward
    float ux = bvx - BALL_R * bw[1], uy = bvy + BALL_R * bw[0];

    // size of the slip
    float us = sqrtf(ux * ux + uy * uy);

    // phase: 2 = rolling (no slip)
    int ph = 2;

    // still slipping: friction acts against the slip
    if (us > 0.02f) {

        // friction force on the ball (N)
        float fx = -mu * PH_G * BALL_M * ux / us, fy = -mu * PH_G * BALL_M * uy / us;

        // it changes the ball's speed...
        bvx += fx / BALL_M * dt; bvy += fy / BALL_M * dt;

        // ...and its spin (torque = contact lever x force)
        bw[0] += (BALL_R * fy) / BALL_I * dt; bw[1] += (-BALL_R * fx) / BALL_I * dt;

        // skidding on oil, hooking where the lane grips
        ph = (mu < 0.1f) ? 0 : 1;
    } else {
        // rolling: a little rolling resistance slows it
        float v = sqrtf(bvx * bvx + bvy * bvy);

        // tiny slow-down (1% of g)
        if (v > 0.01f) { bvx -= 0.01f * PH_G * bvx / v * dt; bvy -= 0.01f * PH_G * bvy / v * dt; }

        // spin matches the rolling speed exactly
        bw[0] = -bvy / BALL_R; bw[1] = bvx / BALL_R;
    }

    // move the ball
    bx += bvx * dt; by += bvy * dt;

    // report the phase
    return ph;
}

// one step of everything near the pins: ball, pins, collisions, floor, walls
static void pins_step(float dt) {

    // clear the force/torque collectors of moving pins
    for (int k = 0; k < 10; k++) { pin_t *p = &pins[k]; memset(p->f, 0, sizeof p->f); memset(p->t, 0, sizeof p->t); }

    // work out every pin's section end points and middles once for this step
    for (int k = 0; k < 10; k++) {

        // pins in the pit are out of play
        if (pins[k].gone) continue;

        // the 5 points along the axis that split the pin into 4 sections
        for (int i = 0; i < 5; i++) pin_point(&pins[k], PIN_SEC[i], sec_pt[k][i]);

        // middle of each section
        for (int i = 0; i < 4; i++) for (int j = 0; j < 3; j++) sec_mid[k][i][j] = 0.5f * (sec_pt[k][i][j] + sec_pt[k][i + 1][j]);
    }

    // force on the ball from the pins this step (sideways and forward only)
    float bfx = 0.0f, bfy = 0.0f;

    // ball center as a 3-D point
    float bc[3] = { bx, by, bz };

    // ---- ball against each pin ----
    for (int k = 0; k < 10 && !b_gutter && !b_gone; k++) {
        // this pin
        pin_t *p = &pins[k];

        // skip pins in the pit, and pins too far away to touch 
        if (p->gone || fabsf(p->c[0] - bx) > 0.6f || fabsf(p->c[1] - by) > 0.6f) continue;

        // deepest overlap between the ball and any section of the pin
        float best = 0.0f, q[3], pr = 0.0f, d = 0.0f;

        // check each section
        for (int sc = 0; sc < 4; sc++) {

            // quick check: ball center too far from this section's middle to touch it
            float g[3]; v_sub(g, bc, sec_mid[k][sc]); float lim = BALL_R + PIN_SEC_R[sc] + PIN_SEC_H[sc];

            // skip it
            if (v_dot(g, g) > lim * lim) continue;

            // closest point on this section's piece of the axis to the ball center
            float qq[3]; float d2 = pt_seg(sec_pt[k][sc], sec_pt[k][sc + 1], bc, qq);

            // too far even for this section's widest part
            if (d2 >= (BALL_R + PIN_SEC_R[sc]) * (BALL_R + PIN_SEC_R[sc])) continue;

            // the pin's real radius at that height
            float r = pin_radius(pin_height_of(p, qq)), dd = sqrtf(d2);

            // overlap with the ball
            float ov = BALL_R + r - dd;

            // keep the deepest
            if (ov > best) { best = ov; pr = r; d = dd; for (int i = 0; i < 3; i++) q[i] = qq[i]; }
        }

        // not touching
        if (best <= 0.0f) continue;

        // touching: wake the pin up
        p->awake = 1;

        // normal from the ball toward the pin
        float n[3]; v_sub(n, q, bc); v_norm(n);

        // contact point on the pin's surface
        float cp[3]; for (int i = 0; i < 3; i++) cp[i] = q[i] - pr * n[i];

        // pin point velocity minus ball velocity
        float vp[3], vrel[3]; pin_vel_at(p, cp, vp);

        // relative velocity (pin minus ball)
        vrel[0] = vp[0] - bvx; vrel[1] = vp[1] - bvy; vrel[2] = vp[2];

        // contact force on the pin
        float F[3]; contact_force(n, BALL_R + pr - d, vrel, K_HIT, ZETA_HIT, BALL_M * PIN_M / (BALL_M + PIN_M), MU_HIT, F);

        // push the pin
        pin_push(p, cp, F);

        // the ball gets the opposite push 
        bfx -= F[0]; bfy -= F[1];
    }

    // ---- pin against pin ----
    for (int j = 0; j < 10; j++) for (int k = j + 1; k < 10; k++) {

        // the two pins
        pin_t *p = &pins[j], *o = &pins[k];

        // nothing to do if both are asleep, or either is in the pit
        if ((!p->awake && !o->awake) || p->gone || o->gone) continue;

        // too far apart to touch: middles of the two pins more than 0.5 m apart 
        float gm[3]; for (int i = 0; i < 3; i++) gm[i] = 0.5f * (sec_pt[j][0][i] + sec_pt[j][4][i]) - 0.5f * (sec_pt[k][0][i] + sec_pt[k][4][i]);

        // skip the pair
        if (v_dot(gm, gm) > 0.25f) continue;

        // deepest overlap between any section of p and any section of o
        float best = 0.0f, ca[3], cb2[3], ra = 0.0f, rb = 0.0f, d = 0.0f;

        // every section of p...
        for (int i = 0; i < 4; i++) {

            // ...against every section of o
            for (int j2 = 0; j2 < 4; j2++) {

                // quick check: section middles too far apart to touch
                float g[3]; v_sub(g, sec_mid[j][i], sec_mid[k][j2]); float lim = PIN_SEC_R[i] + PIN_SEC_R[j2] + PIN_SEC_H[i] + PIN_SEC_H[j2];

                // skip this pair of sections
                if (v_dot(g, g) > lim * lim) continue;

                // closest points between the two pieces of axis
                float x1[3], x2[3]; float d2 = seg_seg(sec_pt[j][i], sec_pt[j][i + 1], sec_pt[k][j2], sec_pt[k][j2 + 1], x1, x2);

                // too far even for the widest parts of these sections
                if (d2 >= (PIN_SEC_R[i] + PIN_SEC_R[j2]) * (PIN_SEC_R[i] + PIN_SEC_R[j2])) continue;

                // real radii at those heights
                float r1 = pin_radius(pin_height_of(p, x1)), r2 = pin_radius(pin_height_of(o, x2)), dd = sqrtf(d2);

                // overlap
                float ov = r1 + r2 - dd;

                // keep the deepest
                if (ov > best) { best = ov; ra = r1; rb = r2; d = dd; for (int k3 = 0; k3 < 3; k3++) { ca[k3] = x1[k3]; cb2[k3] = x2[k3]; } }
            }
        }

        // not touching
        if (best <= 0.0f) continue;

        // touching: both are moving now
        p->awake = 1; o->awake = 1;

        // normal (from pin o toward pin p)
        float n[3]; v_sub(n, ca, cb2);

        // pins exactly on top of each other: push straight up the lane
        if (d < 1e-6f) { n[0] = 0; n[1] = 1; n[2] = 0; } else v_norm(n);

        // contact point between the two surfaces
        float cp[3]; for (int i = 0; i < 3; i++) cp[i] = cb2[i] + (rb + 0.5f * (d - ra - rb)) * n[i];

        // velocities of both pins at that point
        float va[3], vb[3], vrel[3]; pin_vel_at(p, cp, va); pin_vel_at(o, cp, vb); v_sub(vrel, va, vb);

        // contact force on pin p
        float F[3]; contact_force(n, ra + rb - d, vrel, K_HIT, ZETA_HIT, 0.5f * PIN_M, MU_HIT, F);

        // push p one way
        pin_push(p, cp, F);

        // and o the other way
        float Fo[3] = { -F[0], -F[1], -F[2] }; pin_push(o, cp, Fo);
    }

    // ---- each moving pin: floor, walls, gravity, then move ----
    for (int k = 0; k < 10; k++) {
        // this pin
        pin_t *p = &pins[k];

        // asleep or gone: nothing to simulate
        if (!p->awake || p->gone) continue;

        // gravity
        p->f[2] -= PIN_M * PH_G;

        // two directions across the pin's axis (for the 4 points around its base)
        float e1[3], e2[3], z[3] = { 0, 0, 1 }; v_cross(e1, p->a, z);

        // pin almost upright: any sideways direction will do
        if (v_dot(e1, e1) < 1e-6f) { e1[0] = 1; e1[1] = 0; e1[2] = 0; }

        // make it length 1, then get the second direction
        v_norm(e1); v_cross(e2, p->a, e1);

        // floor contact points: 4 around the base rim, plus the belly and the head when lying down
        float pts[6][3]; int np = 0;

        // base center
        float bs[3]; pin_point(p, 0.0f, bs);

        // the 4 base rim points
        for (int i = 0; i < 3; i++) { pts[0][i] = bs[i] + PIN_RB * e1[i]; pts[1][i] = bs[i] - PIN_RB * e1[i]; pts[2][i] = bs[i] + PIN_RB * e2[i]; pts[3][i] = bs[i] - PIN_RB * e2[i]; }

        // four so far
        np = 4;

        // lowest direction across the axis (for the belly and head touching the floor when tipped)
        float dn[3] = { -p->a[0] * (-p->a[2]), -p->a[1] * (-p->a[2]), -1.0f + p->a[2] * p->a[2] };

        // only matters once the pin leans a fair amount
        if (v_dot(dn, dn) > 1e-4f) {

            // make it length 1
            v_norm(dn);

            // belly (widest part, 4.5 in up, radius 6 cm) and head (13 in up, radius 3 cm)
            float bl[3], hd[3]; pin_point(p, 0.114f, bl); pin_point(p, 0.33f, hd);

            // their lowest surface points
            for (int i = 0; i < 3; i++) { pts[4][i] = bl[i] + 0.0605f * dn[i]; pts[5][i] = hd[i] + 0.030f * dn[i]; }

            // six points
            np = 6;
        }

        // floor push at every point that is below the floor
        for (int m = 0; m < np; m++) {

            // above the floor: no contact
            if (pts[m][2] >= 0.0f) continue;

            // velocity of that point
            float vp[3]; pin_vel_at(p, pts[m], vp);

            // floor normal is straight up
            float n[3] = { 0, 0, 1 }, F[3];

            // floor force (the floor does not move)
            contact_force(n, -pts[m][2], vp, K_FLOOR, ZETA_FLOOR, PIN_M, MU_PIN_DECK, F);

            // apply it
            pin_push(p, pts[m], F);
        }

        // side walls (kickbacks): bounce pins back onto the deck
        for (int side = -1; side <= 1; side += 2) {

            // how far past the wall the pin's center is
            float pen = side * p->c[0] + PIN_RC - KICK_X;

            // not touching the wall
            if (pen <= 0.0f) continue;

            // wall normal points back toward the lane
            float n[3] = { -(float)side, 0, 0 }, F[3];

            // wall force at the center of gravity
            contact_force(n, pen, p->v, K_FLOOR, ZETA_HIT, PIN_M, 0.2f, F);

            // apply it
            pin_push(p, p->c, F);
        }

        // move: straight-line part
        for (int i = 0; i < 3; i++) { p->v[i] += p->f[i] / PIN_M * dt; p->c[i] += p->v[i] * dt; }

        // tumbling part 
        for (int i = 0; i < 3; i++) p->w[i] += p->t[i] / PIN_I * dt;

        // remove any spin about the pin's own axis
        float wa = v_dot(p->w, p->a); for (int i = 0; i < 3; i++) p->w[i] -= wa * p->a[i];

        // turn the axis by the tumble
        float da[3]; v_cross(da, p->w, p->a); for (int i = 0; i < 3; i++) p->a[i] += da[i] * dt;

        // keep it a unit vector
        v_norm(p->a);

        // fell off the back of the deck into the pit
        if (p->c[1] > DECK_END + 0.15f) { p->gone = 1; p->awake = 0; continue; }

        // almost still for a while -> put it back to sleep (saves time)
        float sp = sqrtf(v_dot(p->v, p->v)) + 0.2f * sqrtf(v_dot(p->w, p->w));

        // count still time
        p->still = (sp < 0.03f) ? p->still + dt : 0.0f;

        // still for 0.3 s: freeze it
        if (p->still > 0.3f) { p->awake = 0; memset(p->v, 0, sizeof p->v); memset(p->w, 0, sizeof p->w); }
    }

    // ---- the ball: friction with the deck plus the pushes from the pins ----
    if (!b_gone) {

        // pin pushes change the ball's speed
        bvx += bfx / BALL_M * dt; bvy += bfy / BALL_M * dt;

        // and friction with the deck as usual
        ball_lane_step(dt);

        // ball reached the pit
        if (by > DECK_END + 0.2f) b_gone = 1;
    }
}

// saves the current state as replay frame number, fi
static void sim_record(int fi, int ph, int with_pins) {

    // ball position in millimeters
    fr_ball[fi].x = (int16_t)(bx * 1000.0f); fr_ball[fi].y = (int16_t)(by * 1000.0f); fr_ball[fi].z = (int16_t)(bz * 1000.0f);

    // ball speed in cm/s
    fr_ball[fi].v = (int16_t)(sqrtf(bvx * bvx + bvy * bvy) * 100.0f);

    // motion phase
    fr_ball[fi].ph = (uint8_t)ph;

    // whether pin data is included
    fr_has_pins[fi] = (uint8_t)with_pins;

    // no pin data needed while the pins are untouched
    if (!with_pins) return;

    // each pin: base position, tilt and lean direction
    for (int k = 0; k < 10; k++) {
        // this pin
        pin_t *p = &pins[k];

        // base point
        float bs[3]; pin_point(p, 0.0f, bs);

        // base position in mm
        fr_pin[fi][k].x = (int16_t)(bs[0] * 1000.0f); fr_pin[fi][k].y = (int16_t)(bs[1] * 1000.0f);

        // height of the base in mm, or -999 if the pin is in the pit
        fr_pin[fi][k].z = p->gone ? -999 : (int16_t)(bs[2] * 1000.0f);

        // tilt from upright in 0.1 deg
        fr_pin[fi][k].tilt = (int16_t)(acosf(p->a[2] > 1.0f ? 1.0f : (p->a[2] < -1.0f ? -1.0f : p->a[2])) * 572.958f);

        // direction it leans (deg, 0 = toward +x, 90 = down the lane)
        fr_pin[fi][k].dir = (int16_t)(atan2f(p->a[1], p->a[0]) * 57.2958f);
    }
}

// simulates one whole throw from release until everything has stopped
static void sim_run(const launch_t *L) {

    // fresh rack and ball
    sim_reset(L);

    // game clock, next frame time, frame count
    float t = 0.0f, next_frame = 0.0f; int fi = 0;

    // 1 once the ball has touched (or reached) the pins
    int pin_phase = 0;

    // time when the pin action started
    float t_pins = 0.0f;

    // phase of the ball for the replay
    int ph = 0;

    // furthest-out point so far: the ball hooks toward hook_dir, so "out" is the other way
    float x_out = bx;

    // clear the results
    res_hook_boards = 0.0f; res_hook_y = 0.0f; res_gutter = 0; res_entry_x = 0.0f; res_entry_ang = 0.0f; res_entry_v = 0.0f;

    // 1 once the entry numbers are taken
    int entry_taken = 0;

    // run until done (~8 s of game time at most)
    while (t < 8.0f && fi < MAX_FRAMES) {

        // ball still far from the pins: big, cheap steps
        if (!pin_phase && by < LANE_LEN - 0.5f && !b_gutter) {

            // one lane step
            ph = ball_lane_step(DT_LANE);

            // breakpoint: the furthest the ball gets away from the side it hooks toward
            if ((float)(-L->hook_dir) * (bx - x_out) > 0.0f) x_out = bx;

            // first place the lane really grips (start of the hook)
            if (ph == 1 && res_hook_y == 0.0f) res_hook_y = by;

            // advance the clock
            t += DT_LANE;
        } else {
            // near the pins (or in the gutter): small steps with full collisions
            if (!pin_phase) { pin_phase = 1; t_pins = t; }

            // take the entry numbers as the ball reaches the head pin row
            if (!entry_taken && by >= LANE_LEN - 0.3f) {

                // where the ball is across the lane
                res_entry_x = bx;

                // its travel angle
                res_entry_ang = atan2f(bvx, bvy) * 57.2958f;

                // its speed
                res_entry_v = sqrtf(bvx * bvx + bvy * bvy);

                // only once
                entry_taken = 1;
            }

            // one full step
            pins_step(DT_PINS);

            // ball phase for the replay
            ph = b_gutter ? 3 : ph;

            // advance the clock
            t += DT_PINS;

            // anything still moving?
            int moving = !b_gone;

            // check every pin
            for (int k = 0; k < 10; k++) if (pins[k].awake) moving = 1;

            // everything has stopped (and at least half a second of pin action has passed): finished
            if (!moving && t - t_pins > 0.5f) break;

            // give up after 4 s of pin action
            if (t - t_pins > 4.0f) break;
        }

        // time for a new replay frame
        if (t >= next_frame) {

            // save it (pin data once the pin action has started)
            sim_record(fi, ph, pin_phase);

            // make sure the frame data is written before the count goes up 
            __sync_synchronize();

            // one more frame ready
            fi++; sim_frames = fi;

            // next frame time
            next_frame += FRAME_DT;
        }
    }

    // gutter result
    res_gutter = b_gutter;

    // breakpoint position
    res_break_x = x_out;

    // hook = boards travelled back from the breakpoint to the head pin row
    res_hook_boards = res_gutter ? 0.0f : fabsf(res_entry_x - x_out) / BOARD_W;

    // which pins are still standing: upright (less than 25 deg tilt), on the deck, not in the pit
    int mask = 0;

    // check each pin
    for (int k = 0; k < 10; k++) { pin_t *p = &pins[k]; if (!p->gone && p->a[2] > 0.906f && fabsf(p->c[0]) < LANE_HW + 0.02f) mask |= 1 << k; }

    // store it
    res_standing = mask;

    // one last frame showing the final state
    if (fi < MAX_FRAMES) { sim_record(fi, ph, 1); __sync_synchronize(); fi++; sim_frames = fi; }

    // finished
    __sync_synchronize(); sim_done = 1;
}

// ====================== STANCE SETTINGS (set from the webpage) ===================================

// 1 = left-handed bowler (mirrors the stance and the hook direction)
static volatile int set_lefty = 0;

// board the ball is laid down on at the foul line (counted from the throwing-hand side, 20 = middle)
static volatile int set_start_board = 16;

// board the bowler aims at on the arrows, 15 ft down the lane
static volatile int set_target_board = 13;

// 0 = realistic (raw sensor data), 1 = casual (aim assist, no backup ball)
static volatile int set_casual = 0;

// ====================== BOWLING GAME LOGIC (10 frames, standard rules and scoring) ===================================

// every pin standing (bit k = pin k+1)
#define FULL_RACK 0x3FF

// pins knocked down on each ball of the game, in order (at most 21 balls in a game)
static int g_rolls[21];

// how many balls have been rolled this game
static int g_nr = 0;

// frame being bowled (0-9 = frames 1-10)
static int g_frame = 0;

// ball within the frame (0 = first, 1 = second, 2 = third ball of the 10th frame)
static int g_ball = 0;

// pins on the deck for the next ball (bit k = pin k+1 standing)
static int g_rack = FULL_RACK;

// 1 once the 10th frame is finished (throws are ignored until a new game)
static int g_over = 0;

// game number: goes up with every new game so the page can tell games apart
static int g_id = 1;

// pins on the deck for the throw now being simulated (the result is checked against these)
static int g_sim_rack = FULL_RACK;

// 1 while a counted throw is being simulated and its result has not been added to the game yet
static volatile int g_pending = 0;

// counts the pins standing in a rack mask
static int pin_count(int m) {

    // number of bits found
    int c = 0;

    // look at each of the 10 pins
    for (int k = 0; k < 10; k++) if (m & (1 << k)) c++;

    // done
    return c;
}

// starts a brand-new game: frame 1, full rack, no balls rolled
static void game_new(void) {

    // no balls yet
    g_nr = 0; g_frame = 0; g_ball = 0;

    // full rack, game running
    g_rack = FULL_RACK; g_over = 0;

    // new game number
    g_id++;
}

// adds one ball to the game: how many pins fell and which are still standing, then works out the next ball
static void game_apply(int knocked, int standing) {

    // finished game: nothing to add
    if (g_over) return;

    // record the ball
    g_rolls[g_nr++] = knocked;

    // pins left standing out of the ones that were on the deck
    int left = standing & g_rack;

    // ---- frames 1-9 ----
    if (g_frame < 9) {

        // first ball, all 10 down = strike: the frame is over, next frame gets a full rack
        if (g_ball == 0 && left == 0) { g_frame++; g_ball = 0; g_rack = FULL_RACK; }

        // first ball, pins left: second ball at exactly the pins still standing (re-spotted on their spots)
        else if (g_ball == 0) { g_ball = 1; g_rack = left; }

        // second ball (spare or open frame): the frame is over, next frame gets a full rack
        else { g_frame++; g_ball = 0; g_rack = FULL_RACK; }

        // done
        return;
    }

    // ---- 10th frame ----
    // first ball: a strike earns a fresh rack, otherwise the second ball is at the pins still standing
    if (g_ball == 0) { g_ball = 1; g_rack = left == 0 ? FULL_RACK : left; return; }

    // second ball
    if (g_ball == 1) {

        // the first ball was a strike: a third ball is earned either way
        if (g_rolls[g_nr - 2] == 10) { g_ball = 2; g_rack = left == 0 ? FULL_RACK : left; return; }

        // a spare: a third ball at a fresh rack
        if (left == 0) { g_ball = 2; g_rack = FULL_RACK; return; }

        // open 10th frame: game over
        g_over = 1; g_rack = FULL_RACK; return;
    }

    // third ball: game over
    g_over = 1; g_rack = FULL_RACK;
}

// standard bowling score: the running total after each frame (-1 = not known yet); returns the frames scored
static int game_score(const int *r, int nr, int *tot) {

    // running total
    int sum = 0;

    // index of the first ball of the frame
    int i = 0;

    // nothing known yet
    for (int f = 0; f < 10; f++) tot[f] = -1;

    // go through the frames
    for (int f = 0; f < 10; f++) {

        // frame not started
        if (i >= nr) return f;

        // strike: 10 plus the next two balls
        if (r[i] == 10) { if (i + 2 >= nr) return f; sum += 10 + r[i + 1] + r[i + 2]; tot[f] = sum; i += 1; continue; }

        // second ball not rolled yet
        if (i + 1 >= nr) return f;

        // spare: 10 plus the next ball
        if (r[i] + r[i + 1] == 10) { if (i + 2 >= nr) return f; sum += 10 + r[i + 2]; tot[f] = sum; i += 2; continue; }

        // open frame: just the pins
        sum += r[i] + r[i + 1]; tot[f] = sum; i += 2;
    }

    // all 10 frames scored
    return 10;
}

// prints the last ball and the running score on the serial monitor
static void game_print(void) {

    // running totals for the 10 frames
    int tot[10];

    // frames scored so far
    int fs = game_score(g_rolls, g_nr, tot);

    // DEBUG: last ball, where the game is now, and the latest total
    printf("BALL %d: %d down | next: frame %d ball %d, rack 0x%03X%s | score %d\n", g_nr, g_rolls[g_nr - 1], g_frame + 1, g_ball + 1, g_rack, g_over ? " (game over)" : "", fs ? tot[fs - 1] : 0);
}

// writes the balls rolled as "7,3,10,..." for the web page
static int game_rolls_str(char *buf, int len) {

    // characters written
    int n = 0;

    // empty to start with
    buf[0] = 0;

    // each ball, comma separated
    for (int k = 0; k < g_nr && n < len - 4; k++) n += snprintf(buf + n, len - n, "%s%d", k ? "," : "", g_rolls[k]);

    // length
    return n;
}

// ====================== RELEASE -> LAUNCH (stage 1: turn the swing into ball speed, line and spin) ===================================

// the launch handed to core 1 (written by core 0 before it signals core 1)
static launch_t sim_job;

// replay streaming state: 0 idle, 1 send "replay start", 2 send frames, 3 send "replay end"
static volatile int rp_state = 0;

// replay frames already sent to the browser
static int rp_sent = 0;

// launch numbers kept for the page: start board, launch angle (deg), lane speed (mph), revs (rpm), axis rotation (deg)
static float ln_board = 0, ln_angle = 0, ln_mph = 0, ln_rpm = 0, ln_axis = 0;

// launch numbers for the page: release pitch (deg) and loft (ft)
static float ln_pitch = 0, ln_loft = 0;

// yaw of the swing (deg, + = toward the right) added up during the forward swing: the aim
static float swing_yaw = 0.0f;

// x position (m) of a board counted from the throwing-hand side (board 20 = middle of the lane)
static float board_to_x(float board) {

    // right-hander: board 1 is at the right edge (+x); left-hander: at the left edge
    return (20.0f - board) * BOARD_W * (set_lefty ? -1.0f : 1.0f);
}

// builds the launch from the swing measured at release and starts core 1 on it; returns false if no ball was rolled
static bool start_ball_sim(float palm_turn, float palm_rate, float snap) {

    // the game is finished: no more balls until a new game is started
    if (g_over) return false;

    // a simulation is still running from the last throw: skip (throws are seconds apart, so rare)
    if (g_pending || (rp_state != 0 && !sim_done)) return false;

    // the pins on the deck for this ball (a full rack, or the pins left standing for a spare)
    sim_job.rack = g_rack; g_sim_rack = g_rack;

    // launch speed: lane speed from the hand speed (mph -> m/s)
    sim_job.speed = last_lane / 2.237f;

    // where the ball is laid down at the foul line
    sim_job.x0 = board_to_x((float)set_start_board);

    // the target on the arrows (15 ft = 4.572 m down the lane)
    float xt = board_to_x((float)set_target_board);

    // planned line from the start board through the target (deg, + = right)
    float planned = atanf((xt - sim_job.x0) / 4.572f) * 57.2958f;

    // aim error; scaled down to be realisitc
    float err = set_casual ? clampf(0.05f * last_aim, -0.4f, 0.4f) : clampf(0.15f * last_aim, -1.0f, 1.0f);

    // final launch angle
    sim_job.angle_deg = planned + err;

    // axis rotation (how much side spin) follows the wrist turn at release
    float turn = fabsf(palm_turn) <= 3.0f ? 0.0f : (fabsf(palm_turn) - 3.0f);

    // 0.6 deg of axis per degree of wrist roll, plus a little from how fast the forearm was rotating
    // at release (only when the wrist actually turned), capped at 75
    float axis = clampf(0.6f * turn + (turn > 0.0f ? 0.02f * fabsf(palm_rate) : 0.0f), 0.0f, 75.0f);

    // casual mode: no backup ball and a little less maximum hook
    sim_job.axis_deg = set_casual ? fminf(axis, 55.0f) : (palm_turn < 0.0f ? -axis : axis);

    // rev rate: base + side-roll speed of the wrist + wrist snap (how sharply the swing speed changes at release)
    // + hand speed (about 300-350 rpm for most swings, so the hook size is mostly set by the wrist roll)
    float rpm = 225.0f + 0.15f * fabsf(palm_rate) + 0.01f * fabsf(snap) + 10.0f * fminf(last_hand, 9.0f);

    // keep it in a human range 
    sim_job.rev_rpm = set_casual ? clampf(rpm, 200.0f, 380.0f) : clampf(rpm, 150.0f, 450.0f);

    // right-handers hook to the left, left-handers to the right
    sim_job.hook_dir = set_lefty ? 1 : -1;

    // loft from the wrist's pitch at release (arm angle: 0 = bottom of the swing, + = in front = lofting)
    float pitch = clampf(last_rel_angle, -45.0f, 60.0f);

    // height of the bottom of the ball above the lane: about 3 cm at the bottom of the swing, higher further forward
    float h = 0.03f + arm_m * (1.0f - cosf(clampf(pitch, 0.0f, 80.0f) * 0.0174533f));

    // upward and forward parts of the launch speed 
    float vz = 0.3f * sim_job.speed * sinf(clampf(pitch, -30.0f, 60.0f) * 0.0174533f), vf = sim_job.speed;

    // time in the air until it lands (h + vz t - g t^2 / 2 = 0)
    float tf = (vz + sqrtf(vz * vz + 2.0f * 9.81f * h)) / 9.81f;

    // loft distance (m), at most 3 m
    sim_job.y0 = clampf(vf * tf, 0.0f, 3.0f);

    // released behind the bottom of the swing = dropped early: the ball thuds down and loses some speed
    if (pitch < -5.0f) sim_job.speed *= clampf(1.0f + 0.01f * pitch, 0.8f, 1.0f);

    // keep copies for the page
    ln_board = (float)set_start_board; ln_angle = sim_job.angle_deg * (set_lefty ? -1.0f : 1.0f); ln_mph = last_lane; ln_rpm = sim_job.rev_rpm; ln_axis = sim_job.axis_deg; ln_pitch = pitch; ln_loft = sim_job.y0 * 3.281f;

    // reset the replay
    sim_frames = 0; sim_done = 0; rp_sent = 0;

    // make sure all of the above is in memory before core 1 is told to start
    __sync_synchronize();

    // tell core 1 to simulate this throw
    multicore_fifo_push_blocking(1);

    // start streaming the replay to the page
    rp_state = 1;

    // this ball counts: its result is added to the game when core 1 finishes
    g_pending = 1;

    // a ball was rolled
    return true;
}

// core 1's main loop: wait for a throw, simulate it, repeat
static void core1_main(void) {

    while (true) {

        // sleep until core 0 sends a throw
        (void)multicore_fifo_pop_blocking();

        // make sure we see the launch core 0 wrote
        __sync_synchronize();

        // simulate the whole throw (frames appear in the replay buffer as they are made)
        sim_run(&sim_job);
    }
}

// ====================== SWING STATE MACHINE ===================================

// finishes a throw: stores the results the webpage shows
static void finish_throw(int verdict) {

    // count the throw
    throws++;

    // remember the verdict (speed tier, too gentle, or dropped)
    last_verdict = verdict;

    // fastest hand speed during the forward swing
    last_peak = dps_to_hand_mph(fwd_peak);

    // how far back the wind-up went
    last_back = back_peak;

    // arm angle at release (0 = straight down)
    last_rel_angle = arm_angle;

    // wrist turn angle at release
    last_wrist = wrist_turn;

    // the calibration message has been seen; clear it
    cal_msg = 0;

    // show the result screen
    state = ST_RESULT;

    // DEBUG: print a summary on the serial monitor
    printf("THROW %d: verdict %d, hand %.1f mph, lane %.1f mph, aim %.1f deg, twist %.0f deg/s\n", throws, verdict, last_hand, last_lane, last_aim, last_twist);
}

// the grip opened during the forward swing: measure the release and finish the throw
static void release_ball(void) {

    // sums for the last REL_WINDOW samples
    float sL = 0, sA = 0, sN = 0;

    // add up the ring buffers
    for (int i = 0; i < REL_WINDOW; i++) { sL += rb_L[i]; sA += rb_A[i]; sN += rb_N[i]; }

    // averages = steadier numbers than a single 10 ms sample
    sL /= REL_WINDOW; sA /= REL_WINDOW; sN /= REL_WINDOW;

    // peak forward swing speed just before release, and the wrist snap (sharpest change in swing speed)
    float peakL = 0.0f, snap = 0.0f;

    // look through the last REL_WINDOW samples (oldest first)
    for (int k = 0; k < REL_WINDOW; k++) {

        // this sample and the one before it in time
        float a = rb_L[(rb_i + k) % REL_WINDOW], b = rb_L[(rb_i + k + REL_WINDOW - 1) % REL_WINDOW];

        // fastest forward swing
        if (a > peakL) peakL = a;

        // sharpest change (deg/s per second), skipping the wrap-around pair
        if (k > 0 && fabsf(a - b) / DT_S > snap) snap = fabsf(a - b) / DT_S;
    }

    // ball speed = tangential hand speed (v = omega x arm length) from the MIDDLE value of the last 50 ms:
    // a wrist flick at the moment of release spikes the gyro, and the middle value ignores that spike
    float srt[REL_WINDOW]; for (int k = 0; k < REL_WINDOW; k++) srt[k] = rb_L[k];

    // sort the few values (simple insertion sort)
    for (int a = 1; a < REL_WINDOW; a++) { float v = srt[a]; int b = a - 1; while (b >= 0 && srt[b] > v) { srt[b + 1] = srt[b]; b--; } srt[b + 1] = v; }

    // the middle one
    last_hand = dps_to_hand_mph(srt[REL_WINDOW / 2]);

    // (the peak is still used for the wrist snap below)
    (void)peakL;

    // aim = yaw of the swing at release relative to the stance (the grip-press marker = facing the pins):
    // the hand's forward direction now vs at the stance, both seen from above (deg, + = right)
    float cr = cosf(wrist_turn * 0.0174533f), sr = sinf(wrist_turn * 0.0174533f), nr[3], n0w[3], nw[3];

    // the forward axis turned by the wrist (the same way the swing code does)
    for (int k = 0; k < 3; k++) nr[k] = ax_N[k] * cr - ax_L[k] * sr;

    // forward direction at the stance, in room axes
    q_rot(q_mark, ax_N, n0w);

    // forward direction now, in room axes
    q_rot(qo, nr, nw);

    // turn between the two, seen from above (room z = up); right = clockwise = negative, so flip the sign
    last_aim = -atan2f(n0w[0] * nw[1] - n0w[1] * nw[0], n0w[0] * nw[0] + n0w[1] * nw[1]) * 57.2958f;

    // keeps it sensible
    last_aim = clampf(last_aim, -30.0f, 30.0f);

    // (sideways spin average is not needed any more)
    (void)sN;

    // wrist twist about the arm = side spin on the ball
    last_twist = sA;

    // swung harder than needed?
    last_hard = last_hand > SAFE_MPH;

    // ball speed the lane simulation will use
    last_lane = hand_to_lane_mph(last_hand);

    // verdict: too gentle, or the speed tier
    finish_throw(last_hand < GENTLE_MPH ? 3 : mph_to_tier(last_hand));

    // wrist turn at release in the "palm" sense: + = turned the right way for this hand
    float palm = -wrist_turn * (set_lefty ? -1.0f : 1.0f);

    // send the ball down the lane: core 1 simulates it (ignored once the game is over)
    (void)start_ball_sim(palm, sA, snap);
}

// runs once per sample: calibration, or which part of the swing the player is in
static void swing_update(void) {

    // true only on the sample where the grip goes from open to held
    bool pressed = grip && !grip_prev;

    // remember for next time
    grip_prev = grip;

    // the web page asked for a new calibration
    if (cal_request) { cal_request = false; cal_start(); }

    // arm and wrist angles come from the IMU alone, every sample, grip or no grip
    if (orient_on) orient_update();

    // grip pressed for a new swing -> the marker is set to this orientation (palm up = 0 deg) and 0 is shown for 1 s
    if (pressed && state < ST_CAL_DOWN) { wrist_mark_now(); mark_hold = 100; }

    // the 1 s "show 0" period counts down (it ends early if the swing starts)
    if (mark_hold > 0) mark_hold = (state == ST_BACK || state == ST_FORWARD) ? 0 : mark_hold - 1;

    // wrist turn shown at all times (grip held or not): the IMU's twist about the forearm from the marker
    if (orient_on && mark_ok && state < ST_CAL_DOWN) {

        // 0 during the short period after a press, otherwise the measured twist
        wrist_turn = (mark_hold > 0) ? 0.0f : wrist_twist();

        // dial range -135..+225 (so 180 = palm down never flips to -180)
        if (wrist_turn <= -135.0f) wrist_turn += 360.0f;
    }

    // during calibration, the calibration code handles everything else
    if (state >= ST_CAL_DOWN) { calibration_update(pressed); return; }

    // store them in the ring buffers for the release average
    rb_L[rb_i] = w_L; rb_A[rb_i] = w_A; rb_N[rb_i] = w_N;

    // move to the next slot (wrap around)
    rb_i = (rb_i + 1) % REL_WINDOW;

    // live hand speed
    hand_mph = dps_to_hand_mph(w_L);

    // decide what happens next based on the current state
    switch (state) {

    // waiting for the player to pick up the ball
    case ST_IDLE:

        // grip pressed -> get ready for a new throw
        if (grip) {

            // the deepest backswing so far is where the arm is right now
            back_peak = arm_angle;

            // reset the fastest forward speed for this throw
            fwd_peak = 0;

            // move to READY
            state = ST_READY;
        }

        // nothing else to do while idle
        break;

    // holding the ball
    case ST_READY:

        // let go without swinging -> back to idle
        if (!grip) { state = ST_IDLE; break; }

        // arm starts moving backwards -> backswing
        if (w_L < -MOVE_START_DPS) state = ST_BACK;

        // arm starts moving forwards with no backswing -> straight to forward
        else if (w_L > MOVE_START_DPS) { state = ST_FORWARD; swing_yaw = 0.0f; }

        // done for this sample
        break;

    // winding up: arm going backwards
    case ST_BACK:

        // remember the deepest point of the wind-up
        if (arm_angle < back_peak) back_peak = arm_angle;

        // let go during the backswing -> ball dropped behind you (nothing rolls)
        if (!grip) { last_hand = 0; last_lane = 0; last_aim = 0; last_twist = 0; last_hard = false; finish_throw(4); break; }

        // arm now clearly moving forwards -> forward swing
        if (w_L > FORWARD_DPS) { state = ST_FORWARD; swing_yaw = 0.0f; }

        // done for this sample
        break;

    // swinging forwards toward release
    case ST_FORWARD:

        // add up the forearm's yaw (turning the swing off to the side): the aim at release
        swing_yaw += -w_N * DT_S;

        // remember the fastest forward speed
        if (w_L > fwd_peak) fwd_peak = w_L;

        // current speed tier (slow / medium / fast) for the live display
        tier = mph_to_tier(hand_mph);

        // grip released -> the ball is let go: this is the release point
        if (!grip) { release_ball(); break; }

        // arm swung backwards again without letting go -> treat it as a new wind-up
        if (w_L < -FORWARD_DPS) state = ST_BACK;

        // done for this sample
        break;

    // showing the result of the last throw
    case ST_RESULT:

        // pressing the grip again starts the next throw
        if (grip) state = ST_IDLE;

        // done
        break;
    }
}

// ====================== TINY DHCP SERVER (gives the laptop an IP address on the Pico's network) ===================================

// dhcp server listens on UDP port 67
#define DHCP_SERVER_PORT 67

// dhcp clients listen on UDP port 68
#define DHCP_CLIENT_PORT 68

// up to 4 devices can get an address 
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

    // table full -> ignore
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

    // out of memory -> give up on this reply (the device will retry)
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

// ====================== WEB PAGE (sent to the browser once; then listens to events) ===================================

// the whole page is one C string. Each line below is one line of HTML/CSS/JavaScript.
static const char PAGE[] =
    // tell the browser this is an HTML5 page
    "<!doctype html><html><head><meta charset='utf-8'>"

    // make it fit phones and laptops
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"

    // browser tab title, then start the styles
    "<title>PicoBowl</title><style>"

    // color tokens for the dark theme
    ":root{--bg:#0b0d12;--pan:#141821;--pan2:#1a1e27;--line:#2a303d;--tx:#e6e9ef;--mut:#8b93a7;--acc:#f2c94c;--good:#5ec27a}"

    // whole window, no page scrolling: the game fills the screen
    "html,body{height:100%}body{margin:0;font:14px/1.4 system-ui,-apple-system,'Segoe UI',sans-serif;background:var(--bg);color:var(--tx);overflow:hidden;display:flex;flex-direction:column}"

    // buttons
    "button{font:inherit;font-weight:600;border:1px solid #3a4152;border-radius:6px;padding:6px 12px;background:#1f2430;color:var(--tx);cursor:pointer}button:hover{background:#2a3040}"

    // slim top bar: name, frame and ball, connection dot, menu
    "#top{display:flex;align-items:center;gap:14px;padding:8px 16px;background:#07080b;border-bottom:1px solid var(--line)}"

    // game name
    "#top h1{font-size:16px;margin:0;font-weight:700;letter-spacing:.08em}"

    // frame / ball text in the top bar
    "#gstat{flex:1;color:var(--mut);font-size:14px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}"

    // connection status dot
    "#dot{width:10px;height:10px;border-radius:50%;background:#e0a030;display:inline-block;box-shadow:0 0 8px currentColor}#dott{font-size:14px;font-weight:600;color:#e0a030;white-space:nowrap}"

    // calibration instruction bar (hidden when not calibrating)
    "#cal{display:none;padding:12px 16px;background:#3a3112;border-bottom:1px solid #6b5a1e;color:#f3e2a6;font-size:15px}"

    // scoreboard strip
    "#board{display:flex;gap:0;padding:10px 16px;background:var(--pan);border-bottom:1px solid var(--line)}"

    // player name cell
    "#board .nm{display:flex;align-items:center;padding:0 16px 0 4px;font-weight:700;color:var(--mut);letter-spacing:.06em}"

    // one frame of the scoreboard
    ".fr{flex:1;min-width:0;border:1px solid #39404f;border-right:none;background:var(--pan2)}.fr:last-child{border-right:1px solid #39404f}"

    // frame number above the boxes
    ".fr .fn{font-size:11px;color:var(--mut);text-align:center;border-bottom:1px solid #39404f;padding:1px 0}"

    // the row of ball boxes (2 per frame, 3 in the 10th)
    ".fr .bx{display:flex;justify-content:flex-end;height:28px}"

    // one ball box
    ".fr .bx span{width:28px;max-width:34%;display:flex;align-items:center;justify-content:center;border-left:1px solid #39404f;border-bottom:1px solid #39404f;font-weight:700;font-size:17px}"

    // running total under the boxes
    ".fr .tt{height:34px;display:flex;align-items:center;justify-content:center;font-size:22px;font-weight:700}"

    // the frame being bowled
    ".fr.cur{background:#252b3a;box-shadow:inset 0 0 0 2px var(--acc)}"

    // strike and spare marks
    ".mk{color:var(--acc)}"

    // total column
    ".fr.tot{flex:.8}.fr.tot .tt{height:63px;font-size:28px;color:var(--acc)}"

    // main area: front view (wide) and bird's-eye view (narrow)
    "#stage{flex:1;min-height:0;display:flex;gap:10px;padding:10px 16px 14px}"

    // front view cell, fills the space
    "#fv{flex:1;min-width:0;position:relative;border:1px solid var(--line);border-radius:8px;overflow:hidden;background:#0b0d12}"

    // bird's-eye cell: keeps the lane drawing's shape
    "#bv{height:100%;aspect-ratio:360/1000;border:1px solid var(--line);border-radius:8px;overflow:hidden;background:var(--pan2)}"

    // game canvases fill their cells
    "#fv canvas,#bv canvas{display:block;width:100%;height:100%}"

    // prompt shown at the bottom of the front view
    "#msg{position:absolute;left:0;right:0;bottom:18px;text-align:center;font-size:18px;color:var(--tx);text-shadow:0 1px 3px #000;pointer-events:none}"

    // game over card in the middle of the front view
    "#over{display:none;position:absolute;inset:0;background:rgba(5,6,9,.72);align-items:center;justify-content:center;flex-direction:column;gap:14px}"

    // game over title and score
    "#over h2{margin:0;font-size:26px;color:var(--mut);letter-spacing:.1em}#over .fs{font-size:72px;font-weight:800;color:var(--acc);line-height:1}"

    // big new game button
    "#over button{font-size:18px;padding:10px 26px;background:var(--acc);color:#111;border:none}"

    // hidden menu: slides in from the right with the sensor data and settings
    "#drawer{position:fixed;top:0;right:0;bottom:0;width:min(1200px,96vw);background:#11141a;border-left:1px solid var(--line);transform:translateX(102%);transition:transform .25s;overflow-y:auto;z-index:10;padding:0 18px 24px;box-sizing:border-box}"

    // menu open
    "#drawer.open{transform:none;box-shadow:-20px 0 40px rgba(0,0,0,.5)}"

    // menu header row with the buttons
    "#drawer .dh{position:sticky;top:0;background:#11141a;display:flex;align-items:center;gap:12px;padding:12px 0;border-bottom:1px solid var(--line);margin-bottom:12px;z-index:1}"

    // menu title
    "#drawer .dh h1{font-size:16px;margin:0;flex:1}"

    // connection text and checkbox labels in the menu
    "#conn,#drawer label{font-size:13px;color:#c3c9d6}"

    // row of number tiles
    ".tiles{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));gap:12px}"

    // panels and tiles: dark boxes with a thin border
    ".box{background:var(--pan2);border:1px solid var(--line);border-radius:8px;padding:12px 14px}"

    // small grey label above each number
    ".lab{font-size:12px;color:var(--mut);text-transform:uppercase;letter-spacing:.04em}"

    // big number
    ".val{font-size:28px;font-weight:700;margin-top:2px}"

    // small unit after a number
    ".unit{font-size:14px;font-weight:500;color:var(--mut)}"

    // second line under a big number
    ".sub{font-size:12px;color:var(--mut)}"

    // colored state label
    "#state{display:inline-block;margin-top:4px;padding:3px 10px;border-radius:5px;font-size:20px;font-weight:700;color:#fff;background:#6b7385}"

    // tracker row: mini figure, arm tracker, wrist tracker side by side
    ".grid3{display:grid;grid-template-columns:minmax(0,.9fr) minmax(0,1fr) minmax(0,1fr);gap:12px;margin-top:12px}"

    // throw details and stance settings side by side
    ".grid2{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);gap:12px;margin-top:12px}"

    // stance controls
    ".ctl{display:block;margin:8px 0 2px;font-size:13px;color:#c3c9d6}.ctl input,.ctl select{width:100%}"

    // panel titles
    "h2{font-size:13px;margin:0 0 8px;font-weight:600;color:#c3c9d6}"

    // menu canvases scale to their box
    ".box canvas{display:block;width:100%;height:auto}"

    // tables in the menu
    "table{width:100%;border-collapse:collapse;font-size:13px}th,td{padding:6px 8px;border-bottom:1px solid var(--line);text-align:right}th:first-child,td:first-child,th:nth-child(2),td:nth-child(2){text-align:left}th{color:var(--mut);font-weight:600}"

    // narrow screens: smaller scoreboard, no bird's-eye view, menu panels stacked
    "@media(max-width:800px){#bv{display:none}.fr .bx span{font-size:13px}.fr .tt{font-size:15px}#board .nm{display:none}.grid3,.grid2{grid-template-columns:1fr}.tiles{grid-template-columns:repeat(2,minmax(0,1fr))}}"

    // end of styles; top bar: name, frame and ball, connection dot, full screen and menu buttons
    "</style></head><body><div id='top'><h1>PICO BOWL</h1><span id='gstat'>Frame 1</span><span id='dot' title='connection'></span><span id='dott'>Connection Status: Connecting</span><button onclick='fullScr()'>Full Screen</button><button onclick='menu(1)'>Menu</button></div>"

    // calibration instructions appear here (always visible while calibrating)
    "<div id='cal'></div>"

    // the scoreboard (filled in by the script)
    "<div id='board'></div>"

    // the game: front view with the prompt and game over card, then the bird's-eye view
    "<div id='stage'><div id='fv'><canvas id='front'></canvas><div id='msg'></div><div id='over'><h2>GAME OVER</h2><div class='fs' id='fscore'>0</div><button onclick='newGame()'>New game</button></div></div><div id='bv'><canvas id='bird'></canvas></div></div>"

    // hidden menu: header with the settings buttons
    "<div id='drawer'><div class='dh'><h1>Menu · sensor data and settings</h1><span id='conn'>connecting</span><label><input type='checkbox' id='lefty'> Left-handed</label><button onclick='recal()'>Recalibrate</button><button onclick='newGame()'>New game</button><button onclick='menu(0)'>Close</button></div>"

    // number tiles
    "<div class='tiles'><div class='box'><div class='lab'>Swing state</div><div id='state'>-</div><div class='sub' id='stsub'>&nbsp;</div></div>"

    // swing speed tile
    "<div class='box'><div class='lab'>Swing speed</div><div class='val'><span id='mph'>0.0</span> <span class='unit'>mph</span></div><div class='sub'><span id='dps'>0</span> deg/s</div></div>"

    // wrist turn tile
    "<div class='box'><div class='lab'>Wrist turn</div><div class='val'><span id='wa'>0</span> <span class='unit'>deg</span></div><div class='sub'><span id='wr'>0</span> deg/s</div></div>"

    // arm angle tile
    "<div class='box'><div class='lab'>Arm angle</div><div class='val'><span id='ang'>0</span> <span class='unit'>deg</span></div><div class='sub'>0 = straight down, + = forward</div></div>"

    // grip and arm length tile
    "<div class='box'><div class='lab'>Grip / arm length</div><div class='val' id='grip'>-</div><div class='sub'>arm <span id='arm'>-</span> · attempts <span id='n'>0</span></div></div></div>"

    // the three trackers
    "<div class='grid3'><div class='box'><h2>Mini figure (copies your arm and wrist)</h2><canvas id='fig' width='460' height='470'></canvas></div>"

    // arm tracker
    "<div class='box'><h2>Arm tracker (side view, bowler facing right)</h2><canvas id='pend' width='600' height='470'></canvas></div>"

    // wrist tracker
    "<div class='box'><h2 id='wtitle'>Wrist turn tracker</h2><canvas id='wrist' width='600' height='470'></canvas></div></div>"

    // last throw details with its pin diagram
    "<div class='grid2'><div class='box'><h2>Last throw <span class='sub' id='rpres'>(waiting for a throw)</span></h2><table id='thr'></table><canvas id='pind' width='220' height='150' style='width:220px;margin:10px auto'></canvas><div class='sub'>Path color: <span style='color:#5b9be0'>skid</span> · <span style='color:#e0a030'>hook</span> · <span style='color:#3fb950'>roll</span> · dashed line (bird's-eye) = aim line</div></div>"

    // stance settings
    "<div class='box'><h2>Stance</h2><label class='ctl'>Start board (foul line): <b id='sbv'>16</b><input id='sb' type='range' min='3' max='37' value='16'></label><label class='ctl'>Aim at board (arrows, 15 ft): <b id='tbv'>13</b><input id='tb' type='range' min='3' max='37' value='13'></label>"

    // realistic or casual mode
    "<label class='ctl'>Mode<select id='mode'><option value='0'>Realistic (raw sensor data)</option><option value='1'>Casual (aim assist)</option></select></label></div></div>"

    // every swing attempt (newest on top), then the end of the menu and the start of the script
    "<div class='box' style='margin-top:12px'><h2>Swing attempts</h2><table id='hist'><tr><th>#</th><th>Result</th><th>Pins</th><th>Release speed</th><th>Peak speed</th><th>Backswing</th><th>Release angle</th><th>Wrist turn at release</th><th>Wrist rate at release</th></tr></table></div></div><script>"

    // shortcut to find an element by id
    "const $=id=>document.getElementById(id);"

    // ask the Pico to start calibration again
    "function recal(){fetch('/cal').catch(()=>{})}"

    // game state shown on the page (the Pico is the referee): game number, frame, ball, rack, game over, balls rolled
    "let G={gid:0,gf:0,gb:0,gk:1023,go:0,gr:'',key:''},LRP=null,tmsg='',tmsgT=0,menuOpen=false;"

    // open (1) or close (0) the menu
    "function menu(o){menuOpen=!!o;$('drawer').classList.toggle('open',menuOpen)}"

    // full screen on or off
    "function fullScr(){const d=document;if(d.fullscreenElement)d.exitFullscreen();else d.documentElement.requestFullscreen().catch(()=>{})}"

    // the Escape key closes the menu
    "document.addEventListener('keydown',e=>{if(e.key==='Escape')menu(0)});"

    // ask the Pico for a new game and clear the board straight away
    "function newGame(){fetch('/new').catch(()=>{});RP=null;LRP=null;setGame({gid:-1,gf:0,gb:0,gk:1023,go:0,gr:''});menu(0)}"

    // sizes a canvas to its box on screen (sharp on high-resolution screens) and returns its drawing context
    "function fitCv(cv){const r=window.devicePixelRatio||1,w=Math.max(1,Math.round(cv.clientWidth*r)),h=Math.max(1,Math.round(cv.clientHeight*r));if(cv.width!==w||cv.height!==h){cv.width=w;cv.height=h}return cv.getContext('2d')}"

    // the rack a replay message was bowled at (full rack if not given)
    "function rkOf(x){return x&&x.rk!==undefined?x.rk:1023}"

    // counts the pins standing in a rack (bit k = pin k+1)
    "function pc(m){let c=0;for(let k=0;k<10;k++)if(m&(1<<k))c++;return c}"

    // the pins standing in a rack as text, e.g. 7-10
    "function leaveTxt(m){const s=[];for(let k=0;k<10;k++)if(m&(1<<k))s.push(k+1);return s.join('-')}"

    // one ball's mark in a box: - for no pins, otherwise the count
    "function mk(v){return v===undefined?'':v===0?'-':String(v)}"

    // standard scoring: the marks for each frame's boxes and the running total after each frame (null = not known yet)
    "function scoreGame(r){const M=[],T=[];let i=0;"

    // frames 1-9: a strike is one ball (X in the second box), otherwise two balls (/ for a spare)
    "for(let f=0;f<9;f++){if(i>=r.length){M.push(['','']);continue}if(r[i]===10){M.push(['','X']);i++}else{const a=r[i],b=r[i+1];M.push([mk(a),b===undefined?'':(a+b===10?'/':mk(b))]);i+=2}}"

    // 10th frame: up to three balls; a strike or spare earns a fresh rack for the next ball
    "{const a=r[i],b=r[i+1],c=r[i+2],fresh=a===10?b===10:a+b===10;M.push([a===10?'X':mk(a),b===undefined?'':(a===10?(b===10?'X':mk(b)):(a+b===10?'/':mk(b))),c===undefined?'':(fresh?(c===10?'X':mk(c)):(b+c===10?'/':mk(c)))])}"

    // running totals: open = pins, spare = 10 + next ball, strike = 10 + next two balls (blank until those are rolled)
    "i=0;let s=0,ok=true;for(let f=0;f<10;f++){const a=r[i],b=r[i+1],c=r[i+2];if(a===undefined){ok=false;T.push(null);continue}if(a===10){if(c===undefined)ok=false;else s+=10+b+c;i+=1}else if(b===undefined){ok=false;i+=2}else if(a+b===10){if(c===undefined)ok=false;else s+=10+c;i+=2}else{s+=a+b;i+=2}T.push(ok?s:null)}"

    // done
    "return{M,T}}"

    // draws the scoreboard, the frame and ball in the top bar, and the game over card
    "function renderBoard(){const r=G.gr?G.gr.split(',').map(Number):[],S=scoreGame(r);let h=`<div class='nm'>PLAYER</div>`;"

    // one cell per frame: the ball boxes and the running total (the frame being bowled is highlighted)
    "for(let f=0;f<10;f++){const bx=S.M[f].map(m=>`<span class='${m==='X'||m==='/'?'mk':''}'>${m}</span>`).join('');h+=`<div class='fr${!G.go&&f===G.gf?' cur':''}'><div class='fn'>${f+1}</div><div class='bx'>${bx}</div><div class='tt'>${S.T[f]===null?'':S.T[f]}</div></div>`}"

    // the total so far
    "const tv=S.T.filter(v=>v!==null),tot=tv.length?tv[tv.length-1]:0;h+=`<div class='fr tot'><div class='fn'>TOTAL</div><div class='tt'>${tot}</div></div>`;$('board').innerHTML=h;"

    // top bar text and the game over card (shown once the last ball's replay is over)
    "$('gstat').textContent=G.go?'Game over':`Frame ${G.gf+1}  ·  Ball ${G.gb+1}`;$('over').style.display=G.go&&!RP?'flex':'none';$('fscore').textContent=tot}"

    // takes a new game state (from a live frame or a finished replay) and redraws the board only if it changed
    "function setGame(d){const key=[d.gid,d.gf,d.gb,d.gk,d.go,d.gr].join('|');if(key===G.key)return;G={gid:d.gid,gf:d.gf,gb:d.gb,gk:d.gk,go:d.go,gr:d.gr||'',key};renderBoard()}"

    // the line of text at the bottom of the front view: what to do next
    "function prompt(d,now){let m='';if(d.st>=5)m='Calibrating: follow the steps at the top';else if(now<tmsgT)m=tmsg;else if(G.go||RP)m='';"

    // swing states while the grip is held
    "else if(d.st==2)m='Backswing';else if(d.st==3)m='Forward swing: let go of the grip to release';else if(d.st==1)m='Ready: swing back, then forward, and let go';"

    // waiting for the next ball
    "else m=G.gk!==1023?'Spare attempt: '+leaveTxt(G.gk)+' standing. Hold the grip to start':'Hold the grip to start your approach';if($('msg').textContent!==m)$('msg').textContent=m}"

    // empty scoreboard until the Pico reports the game
    "renderBoard();"

    // small pin chart in the corner of the front view: the rack waiting for the ball, or the pins left after it (white = standing)
    "function drawDeck(c){const m=RP?(RP.done?RP.res.stand&rkOf(RP.res):rkOf(RP.L)):G.gk,ox=70,oy=118;c.fillStyle='rgba(10,12,16,.6)';c.fillRect(14,14,112,118);SPOT.forEach((s,k)=>{const x=ox+s[0]*100,y=oy-6-s[1]*100,up=m&(1<<k);c.fillStyle=up?'#f4f4f4':'rgba(255,255,255,.12)';c.beginPath();c.arc(x,y,10,0,7);c.fill();if(up){c.fillStyle='#11141a';c.font='bold 11px system-ui';c.textAlign='center';c.fillText(k+1,x,y+4)}})}"

    // remember the left-handed switch in this browser (ignored if storage is blocked)
    "try{$('lefty').checked=localStorage.getItem('pb_lefty')==='1'}catch(e){}"

    // save the switch when it changes
    "$('lefty').onchange=()=>{try{localStorage.setItem('pb_lefty',$('lefty').checked?'1':'0')}catch(e){}};"

    // palm angle convention: 0 = palm up, + = turning counterclockwise for a right hand (seen from behind), 180 = palm down
    "function palm(v){return -v*($('lefty').checked?-1:1)}"

    // state names and colors: idle and ready both count as STABLE
    "const SN={0:['STABLE','#5c6478','grip not held'],1:['STABLE','#2f6fb3','grip held, ready'],2:['BACK','#c77700','backswing'],3:['FORWARD','#2e8b3a','forward swing'],4:['RELEASE','#c0392b','grip released']};"

    // calibration step instructions
    "const CAL={5:'Calibration 1 of 3: let your arm hang straight down at your side, palm facing forward, then press the grip and hold the pose for a moment.',6:'Calibration 2 of 3: raise your arm straight out in front of you, palm up (this sets wrist 0°), then press the grip and hold the pose for a moment.',7:'Calibration 3 of 3: hold the grip, swing gently back and forth 2-3 times, then let go.'};"

    // calibration result messages
    "const CM=['','Your arm moved too far from the pose. Please repeat this step (small fidgets are fine).','The two poses were not about 90 degrees apart. Starting again from step 1.','Practice swing too small to measure arm length; using 0.60 m.','Calibration complete.'];"

    // verdict names for the attempts table
    "const VERD=['Slow','Medium','Fast','Too gentle','Released during backswing'];"

    // last attempt number seen, and recent positions for the tracker trails
    "let lastN=-1,trail=[],wtrail=[];"

    // latest values from the Pico (tgt) and the smoothed values drawn on screen (disp)
    "let tgt={ang:0,wa:0,st:0,cal:false},disp={ang:0,wa:0};"

    // ball-release animation for the mini figure: start time, start x, speed (px/s)
    "let relT=0,relX=0,relV=0;"

    // link quality: arrival times of recent messages and the smallest clock offset seen
    "let arr=[],minOff=1e9;"

    // draws the pendulum tracker: pivot = shoulder, 0 deg = arm straight down
    "function drawPend(ang,wa,st){const cv=$('pend'),c=cv.getContext('2d'),W=cv.width,H=cv.height,cx=W/2,cy=150,Lp=260;c.clearRect(0,0,W,H);"

    // angle scale: arc with a tick every 15 degrees from -90 to +90
    "c.strokeStyle='#2a303d';c.lineWidth=2;c.beginPath();c.arc(cx,cy,Lp,0,Math.PI);c.stroke();c.font='17px system-ui';c.fillStyle='#8b93a7';c.textAlign='center';"

    // ticks and labels on the arc
    "for(let a=-90;a<=90;a+=15){const r=a*Math.PI/180,x=cx+Lp*Math.sin(r),y=cy+Lp*Math.cos(r);c.strokeStyle='#4a5263';c.beginPath();c.moveTo(cx+(Lp-8)*Math.sin(r),cy+(Lp-8)*Math.cos(r));c.lineTo(x,y);c.stroke();if(a%30==0)c.fillText(a+'°',cx+(Lp+20)*Math.sin(r),cy+(Lp+20)*Math.cos(r)+4)}"

    // side labels: behind the bowler on the left, toward the pins on the right
    "c.fillText('BACK',44,cy-24);c.fillText('FORWARD',W-58,cy-24);"

    // trail of recent hand positions, fading out
    "trail.forEach((p,i)=>{const r=p.a*Math.PI/180;c.fillStyle=`rgba(91,155,224,${(i+1)/trail.length*.45})`;c.beginPath();c.arc(cx+Lp*Math.sin(r),cy+Lp*Math.cos(r),5,0,7);c.fill()});"

    // the arm from shoulder to hand, colored by state
    "const r=ang*Math.PI/180,hx=cx+Lp*Math.sin(r),hy=cy+Lp*Math.cos(r),col=(SN[st]||['','#6b7385'])[1];c.strokeStyle=col;c.lineWidth=6;c.lineCap='round';c.beginPath();c.moveTo(cx,cy);c.lineTo(hx,hy);c.stroke();"

    // shoulder pivot
    "c.fillStyle='#e6e9ef';c.beginPath();c.arc(cx,cy,7,0,7);c.fill();"

    // the hand / ball
    "c.fillStyle='#1a1e27';c.strokeStyle=col;c.lineWidth=4;c.beginPath();c.arc(hx,hy,22,0,7);c.fill();c.stroke();"

    // line across the ball showing the wrist turn angle (0 = no turn)
    "const w=wa*Math.PI/180;c.strokeStyle='#e0a030';c.lineWidth=3;c.beginPath();c.moveTo(hx-18*Math.cos(w),hy-18*Math.sin(w));c.lineTo(hx+18*Math.cos(w),hy+18*Math.sin(w));c.stroke();"

    // angle readout under the pivot
    "c.fillStyle='#e6e9ef';c.font='600 21px system-ui';c.fillText('arm '+ang.toFixed(0)+'°   wrist '+wa.toFixed(0)+'°',cx,cy-90)}"

    // draws the wrist tracker: needle points where the palm faces (0 = up, 90 = left for a right hand, 180 = down)
    "function drawWrist(p){const cv=$('wrist'),c=cv.getContext('2d'),W=cv.width,H=cv.height,left=!$('lefty').checked,sx=left?-1:1,cx=W/2,cy=H/2-10,Rr=150;c.clearRect(0,0,W,H);"

    // title says which way the scale runs
    "$('wtitle').textContent='Wrist turn tracker (seen from behind the hand, '+(left?'right hand: counterclockwise':'left hand: clockwise')+')';"

    // position on the dial for a palm angle a (degrees)
    "const pt=(a,r)=>{const q=a*Math.PI/180;return[cx+sx*r*Math.sin(q),cy-r*Math.cos(q)]};"

    // three-quarter scale from -90 (turned the other way) through palm up (top) around to palm down (bottom)
    "c.strokeStyle='#2a303d';c.lineWidth=2;c.beginPath();for(let a=-90;a<=180;a+=3){const q=pt(a,Rr);a>-90?c.lineTo(q[0],q[1]):c.moveTo(q[0],q[1])}c.stroke();c.font='17px system-ui';c.textAlign='center';"

    // ticks every 15 degrees, numbers every 45
    "for(let a=-90;a<=180;a+=15){const o=pt(a,Rr),i=pt(a,Rr-8);c.strokeStyle='#4a5263';c.beginPath();c.moveTo(i[0],i[1]);c.lineTo(o[0],o[1]);c.stroke();if(a%45==0){const t=pt(a,Rr+22);c.fillStyle='#8b93a7';c.fillText(a+'°',t[0],t[1]+4)}}"

    // plain-language labels at -90, 0, 90 and 180
    "c.fillStyle='#c3c9d6';c.font='600 18px system-ui';let t=pt(0,Rr+46);c.fillText('palm up',t[0],t[1]+4);t=pt(90,Rr+24);c.fillText(left?'palm left':'palm right',t[0],t[1]+28);t=pt(-90,Rr+24);c.fillText(left?'palm right':'palm left',t[0],t[1]+28);t=pt(180,Rr+46);c.fillText('palm down',t[0],t[1]+4);"

    // trail of recent wrist positions, fading out
    "wtrail.forEach((v,i)=>{const q=pt(Math.max(-105,Math.min(195,v)),Rr);c.fillStyle=`rgba(224,160,48,${(i+1)/wtrail.length*.45})`;c.beginPath();c.arc(q[0],q[1],5,0,7);c.fill()});"

    // the needle from the center to the current palm angle (kept just inside the scale)
    "const e=pt(Math.max(-105,Math.min(195,p)),Rr);c.strokeStyle='#e0a030';c.lineWidth=6;c.lineCap='round';c.beginPath();c.moveTo(cx,cy);c.lineTo(e[0],e[1]);c.stroke();"

    // center hub and the end marker
    "c.fillStyle='#e6e9ef';c.beginPath();c.arc(cx,cy,7,0,7);c.fill();c.fillStyle='#1a1e27';c.strokeStyle='#e0a030';c.lineWidth=4;c.beginPath();c.arc(e[0],e[1],20,0,7);c.fill();c.stroke();"

    // big numeric readout in the empty quarter of the dial (between palm down and -90)
    "c.fillStyle='#e6e9ef';c.font='700 44px system-ui';c.textAlign='center';c.fillText(p.toFixed(0)+'°',cx-sx*Rr*.62,cy+Rr*.72);c.font='17px system-ui';c.fillStyle='#8b93a7';c.fillText('wrist turn',cx-sx*Rr*.62,cy+Rr*.72-46)}"

    // draws a bowling ball with three finger holes turned by angle p (deg)
    "function drawBall(c,x,y,p){c.fillStyle='#2f4fa8';c.beginPath();c.arc(x,y,26,0,7);c.fill();c.strokeStyle='#9fb3ff';c.lineWidth=2;c.stroke();"

    // the three holes (thumb + two fingers), rotated with the wrist
    "const q=p*Math.PI/180;c.fillStyle='#0b0e17';[[0,-12],[-7,3],[7,3]].forEach(h=>{c.beginPath();c.arc(x+h[0]*Math.cos(q)-h[1]*Math.sin(q),y+h[0]*Math.sin(q)+h[1]*Math.cos(q),4.5,0,7);c.fill()})}"

    // draws the mini figure (side view, facing right toward the pins)
    "function drawFig(a,p,st,cal,cst){const cv=$('fig'),c=cv.getContext('2d'),W=cv.width,FL=430,sx=200,sy=150,AL=150;c.clearRect(0,0,W,cv.height);"

    // floor line
    "c.strokeStyle='#2a303d';c.lineWidth=2;c.beginPath();c.moveTo(15,FL);c.lineTo(W-15,FL);c.stroke();"

    // body style: light grey, round joints
    "c.strokeStyle='#c3c9d6';c.lineWidth=8;c.lineCap='round';c.lineJoin='round';"

    // legs in a bowling stance: back leg and bent front leg
    "c.beginPath();c.moveTo(190,280);c.lineTo(165,355);c.lineTo(140,FL-4);c.moveTo(190,280);c.lineTo(232,350);c.lineTo(248,FL-4);c.stroke();"

    // torso leaning slightly forward, then the head
    "c.beginPath();c.moveTo(190,280);c.lineTo(sx,sy-12);c.stroke();c.beginPath();c.arc(sx+8,sy-46,22,0,7);c.stroke();"

    // the other arm held out for balance (dimmer, behind the body)
    "c.strokeStyle='#5c6478';c.beginPath();c.moveTo(sx,sy);c.lineTo(sx+55,sy+70);c.lineTo(sx+95,sy+92);c.stroke();"

    // during calibration: dashed yellow arm shows the pose to copy
    "if(cal){const g=(cst==5?0:cst==6?90:Math.sin(performance.now()/350)*35)*Math.PI/180;c.setLineDash([8,8]);c.strokeStyle='#e0c060';c.lineWidth=6;c.beginPath();c.moveTo(sx,sy);c.lineTo(sx+AL*Math.sin(g),sy+AL*Math.cos(g));c.stroke();c.setLineDash([])}"

    // the bowling arm at the measured angle, colored by swing state
    "const r=a*Math.PI/180,hx=sx+AL*Math.sin(r),hy=sy+AL*Math.cos(r),col=cal?'#8b93a7':(SN[st]||['','#5c6478'])[1];c.strokeStyle=col;c.lineWidth=10;c.beginPath();c.moveTo(sx,sy);c.lineTo(hx,hy);c.stroke();"

    // shoulder joint
    "c.fillStyle='#e6e9ef';c.beginPath();c.arc(sx,sy,6,0,7);c.fill();"

    // ball in the hand; after release it rolls away along the floor
    "let bx=hx+Math.sin(r)*20,by=hy+Math.cos(r)*20,spin=p;if(st==4&&relT){const el=(performance.now()-relT)/1000;bx=Math.min(W+40,relX+relV*el);by=FL-27;spin=p+relV*el/26*57.3}drawBall(c,bx,by,spin);"

    // caption: what the figure is doing
    "c.fillStyle='#8b93a7';c.font='17px system-ui';c.textAlign='center';c.fillText(cal?'copy the dashed yellow arm':'arm '+a.toFixed(0)+'°  ·  wrist '+p.toFixed(0)+'°',W/2,FL+28)}"

    // adds one row to the attempts table (newest at the top)
    "function addRow(d){const dropped=d.lv==4,f=(v,u)=>dropped?'-':v+u;$('hist').rows[0].insertAdjacentHTML('afterend',`<tr><td>${d.n}</td><td>${VERD[d.lv]}${d.hard?' (too hard)':''}</td><td id='pins${d.n}'>${dropped?'-':'…'}</td><td>${f(d.lh.toFixed(1),' mph')}</td><td>${f(d.lp.toFixed(1),' mph')}</td><td>${(-d.lb).toFixed(0)}°</td><td>${f(d.la.toFixed(0),'°')}</td><td>${f(palm(d.lw).toFixed(0),'°')}</td><td>${f(palm(d.tw).toFixed(0),' deg/s')}</td></tr>`)}"

    // called for every live message from the Pico (20 per second)
    "function show(d){const now=performance.now();if(!window._setSent){window._setSent=1;sendSet()}"

    // link quality: messages in the last second, and extra delay compared with the best seen
    "arr.push(now);while(arr.length&&arr[0]<now-1000)arr.shift();const off=now-d.t;minOff=Math.min(minOff+.05,off);const lag=off-minOff;"

    // show it in the header, the same way as the console: green good (updates keep coming, little delay), orange poor
    "$('conn').textContent='connected · '+arr.length+' updates/s · delay '+lag.toFixed(0)+' ms';linkSet(arr.length>=10&&lag<250?'good':'poor');window._lastMsg=now;"

    // calibration bar: instructions, capture progress and messages
    "const cal=d.st>=5;$('cal').style.display=cal||d.cs?'block':'none';$('cal').innerHTML=(cal?'<b>'+CAL[d.st]+'</b>':'')+(cal&&d.cap>0?' &nbsp; holding steady '+Math.round(d.cap*2)+'%':'')+(d.cs?' &nbsp; '+CM[d.cs]+(d.cs==4?' Arm length '+d.arm.toFixed(2)+' m.':'')+(d.cs==2?' ('+d.ca.toFixed(0)+'° apart)':''):'');"

    // state tile
    "const s=cal?['CALIBRATING','#8a6d00','follow the steps above']:SN[d.st];$('state').textContent=s[0];$('state').style.background=s[1];$('stsub').textContent=s[2];"

    // number tiles
    "$('mph').textContent=d.hm.toFixed(1);$('dps').textContent=d.sw.toFixed(0);const pa=palm(d.wa);$('wa').textContent=pa.toFixed(0);$('wr').textContent=palm(d.wrate).toFixed(0);$('ang').textContent=d.ang.toFixed(0);"

    // grip, arm length, attempt count
    "$('grip').textContent=d.grip?'Held':'Open';$('arm').textContent=d.cd?d.arm.toFixed(2)+' m':'not calibrated';$('n').textContent=d.n;"

    // keep the last 30 positions (1.5 s) for the pendulum trail
    "trail.push({a:d.ang});if(trail.length>30)trail.shift();wtrail.push(pa);if(wtrail.length>30)wtrail.shift();"

    // a new attempt finished: add a table row (not on the first message)
    "if(d.n!=lastN){if(lastN>=0&&d.n>lastN){addRow(d);if(d.lv==4){tmsg='Ball dropped during the backswing: not counted, try again';tmsgT=now+3500}else if(G.go){tmsg='The game is over: start a new game';tmsgT=now+3500}}lastN=d.n}"

    // ball just released: start the mini figure's roll-away animation from the hand
    "if(d.st==4&&tgt.st!=4){relT=now;relX=200+170*Math.sin(disp.ang*Math.PI/180);relV=80+d.lh*45}"

    // take the game state from the Pico when no replay is waiting to be shown, then update the prompt
    "if(d.gid!==undefined&&(!RP||RP.done||now-RP.tc>25000))setGame(d);prompt(d,now);"

    // hand the new values to the drawing loop (it draws smoothly at screen rate)
    "tgt={ang:d.ang,wa:pa,st:d.st,cal,cst:d.st}}"

    // drawing loop: eases toward the newest values every screen frame so motion looks smooth
    "let lastF=performance.now();function frame(now){const k=1-Math.exp(-(now-lastF)/40);lastF=now;disp.ang+=(tgt.ang-disp.ang)*k;disp.wa+=(tgt.wa-disp.wa)*k;"

    // draw the figure and both trackers
    "if(menuOpen){drawFig(disp.ang,disp.wa,tgt.st,tgt.cal,tgt.cst);drawPend(disp.ang,disp.wa,tgt.st);drawWrist(disp.wa)}drawReplay(now);requestAnimationFrame(frame)}"

    // start the drawing loop
    "requestAnimationFrame(frame);"

    // lane numbers in meters (same as the Pico): length to head pin, half width, board width, gutter, deck end, oil length
    "const LL=18.288,HW=0.52705,BW=2*HW/39,GW=0.235,KX=HW+GW,DE=LL+0.868,OIL=12.19,BR=0.10795,PHT=0.381;"

    // approach: dots 12 ft and 15 ft behind the foul line, on these boards
    "const AP12=-3.658,AP15=-4.572,APB=[3,5,8,11,14,20,26,29,32,35,37];"

    // pin spots: x and distance past the head pin (m)
    "const SPOT=[[0,0],[-.1524,.264],[.1524,.264],[-.3048,.528],[0,.528],[.3048,.528],[-.4572,.792],[-.1524,.792],[.1524,.792],[.4572,.792]];"

    // phase names and colors: skid, hook, roll, gutter
    "const PHN=['SKID','HOOK','ROLL','GUTTER'],PHC=['#5b9be0','#e0a030','#3fb950','#8b93a7'];"

    // the current replay: launch, frames, results, playback clock
    "let RP=null;"

    // turns one frame string from the Pico into numbers (meters, degrees)
    "function parseFrame(s){const [b,p]=s.split('|'),v=b.split(',').map(Number);const f={b:[v[0]/1000,v[1]/1000,v[2]/1000,v[3]/100,v[4]],p:null};"

    // pins: base x, y, z (m), tilt (deg), lean direction (deg); z below -0.9 means in the pit
    "if(p)f.p=p.split(';').map(q=>{const w=q.split(',').map(Number);return[w[0]/1000,w[1]/1000,w[2]/1000,w[3]/10,w[4]]});return f}"

    // pins standing on their spots (used until the ball reaches them)
    "function rackPins(m){return SPOT.map((s,k)=>[s[0],LL+s[1],m&(1<<k)?0:-1,0,0])}"

    // replay start from the Pico: launch numbers
    "function onRS(d){RP={L:d,F:[],res:null,t0:0,started:false,done:false,shown:false,tc:performance.now()};$('rpres').textContent='Ball rolling…';drawThrowInfo()}"

    // replay frames from the Pico (several per message)
    "function onRF(d){if(!RP)return;d.f.forEach((s,j)=>{RP.F[d.i+j]=parseFrame(s)})}"

    // replay end from the Pico: final results
    "function onRE(d){if(!RP)return;RP.res=d}"

    // state at playback time ft (in frames, can be fractional): ball position + pins
    "function stateAt(ft){const F=RP.F,i=Math.min(Math.floor(ft),F.length-1),j=Math.min(i+1,F.length-1),u=Math.min(1,Math.max(0,ft-i));if(i<0||!F[i])return null;"

    // ball blended between two frames for smooth motion
    "const a=F[i].b,b=(F[j]||F[i]).b,ball=a.map((x,k)=>k<4?x+(b[k]-x)*u:x);"

    // pins from the latest frame that has pin data (or the full rack before the hit)
    "let pins=rackPins(rkOf(RP.L));for(let k=i;k>=0;k--)if(F[k]&&F[k].p){pins=F[k].p;break}"

    // ball direction of travel from neighboring frames (for the movement arrow)
    "const q=F[Math.max(0,i-2)].b,dx=a[0]-q[0],dy=a[1]-q[1];return{ball,pins,dir:Math.atan2(dx,dy),idx:i}}"

    // bird's-eye: two parts. top = pin deck at true scale; bottom = whole lane (width stretched 5x so the curve is easy to see)
    "function drawBird(S){const cv=$('bird'),c=fitCv(cv),k=Math.min(cv.width/360,cv.height/1000),W=360,H=1000;c.setTransform(1,0,0,1,0,0);c.clearRect(0,0,cv.width,cv.height);c.setTransform(k,0,0,k,(cv.width-360*k)/2,0);"

    // pin-deck zoom: x -0.8..0.8 m, y 17.95..19.55 m at 190 px per metre
    "const ZX=x=>W/2+x*190,ZY=y=>320-(y-17.95)*190;"

    // lane strip: approach (from 16 ft behind the foul line) up to 18.0 m, x stretched
    "const SX=x=>W/2+x*165,SY=y=>H-12-(y+4.9)*(H-372)/22.9;"

    // ---- lane strip ----
    "c.fillStyle='#262b36';c.fillRect(SX(-KX),SY(18),SX(KX)-SX(-KX),SY(0)-SY(18));c.fillStyle='#c79a5b';c.fillRect(SX(-HW),SY(18),SX(HW)-SX(-HW),SY(0)-SY(18));"

    // approach (where the bowler walks): lighter wood, same width as the lane, with the 12 ft and 15 ft dots
    "c.fillStyle='#e3c08a';c.fillRect(SX(-HW),SY(0),SX(HW)-SX(-HW),SY(-4.9)-SY(0));c.fillStyle='#3a2208';APB.forEach(b=>{const x=SX(-HW+(b-0.5)*BW);[AP12,AP15].forEach(y=>{c.beginPath();c.arc(x,SY(y),2.5,0,7);c.fill()})});"

    // oil pattern (front 40 ft) shown as a cool sheen
    "c.fillStyle='rgba(120,170,255,.22)';c.fillRect(SX(-HW),SY(OIL),SX(HW)-SX(-HW),SY(0)-SY(OIL));"

    // board lines every 5 boards
    "c.strokeStyle='rgba(60,35,10,.35)';c.lineWidth=1;for(let b=5;b<39;b+=5){const x=-HW+b*BW;c.beginPath();c.moveTo(SX(x),SY(0));c.lineTo(SX(x),SY(18));c.stroke()}"

    // foul line
    "c.strokeStyle='#c0392b';c.lineWidth=3;c.beginPath();c.moveTo(SX(-HW),SY(0));c.lineTo(SX(HW),SY(0));c.stroke();"

    // aiming arrows at 15 ft and dots at 7 ft
    "c.fillStyle='#3a2208';for(let b=5;b<39;b+=5){const x=SX(-HW+b*BW),y=SY(4.572);c.beginPath();c.moveTo(x,y-9);c.lineTo(x-4,y+5);c.lineTo(x+4,y+5);c.fill();c.beginPath();c.arc(x,SY(2.13),2,0,7);c.fill()}"

    // distance marks in feet
    "c.fillStyle='#8b93a7';c.font='12px system-ui';c.textAlign='left';[0,15,30,45].forEach(f=>c.fillText(f+' ft',4,SY(f/3.281)+4));c.fillText('oil ends',4,SY(OIL)+4);c.fillText('-12 ft',4,SY(AP12)+4);c.fillText('-15 ft',4,SY(AP15)+4);c.fillText('approach',4,SY(-1.6)+4);"

    // dashed aim line: start board at the foul line through the aim board on the arrows (a ball with no wrist turn follows it exactly)
    "const sgn=$('lefty').checked?-1:1,ax0=(20-(+$('sb').value))*BW*sgn,ax1=(20-(+$('tb').value))*BW*sgn,aimX=y=>ax0+(ax1-ax0)*y/4.572;c.setLineDash([6,5]);c.strokeStyle='rgba(255,255,255,.55)';c.lineWidth=1.5;c.beginPath();c.moveTo(SX(aimX(0)),SY(0));c.lineTo(SX(Math.max(-KX,Math.min(KX,aimX(18)))),SY(18));c.stroke();c.setLineDash([]);"

    // ---- pin deck zoom ----
    "c.fillStyle='#262b36';c.fillRect(ZX(-KX),ZY(19.55),ZX(KX)-ZX(-KX),ZY(17.95)-ZY(19.55));c.fillStyle='#d9b27a';c.fillRect(ZX(-HW),ZY(DE),ZX(HW)-ZX(-HW),ZY(17.95)-ZY(DE));"

    // pit behind the deck
    "c.fillStyle='#0a0c10';c.fillRect(ZX(-KX),ZY(19.55),ZX(KX)-ZX(-KX),ZY(DE)-ZY(19.55));c.fillStyle='#8b93a7';c.fillText('pin deck, true scale (pins 12 in apart)',8,16);c.fillText('whole lane, 60 ft to the head pin (width x5)',8,346);"

    // the aim line continued across the pin deck
    "c.setLineDash([6,5]);c.strokeStyle='rgba(255,255,255,.55)';c.lineWidth=1.5;c.beginPath();c.moveTo(ZX(aimX(17.95)),ZY(17.95));c.lineTo(ZX(aimX(DE)),ZY(DE));c.stroke();c.setLineDash([]);"

    // pins: standing = circle from above, fallen = lying shape pointing the way it fell
    "(S?S.pins:rackPins(G.gk)).forEach((p,k)=>{if(p[2]<-0.9)return;const x=ZX(p[0]),y=ZY(p[1]),tl=p[3]*Math.PI/180,dr=p[4]*Math.PI/180,L=PHT*Math.sin(tl)*190;"

    // standing pin: white circle seen from above
    "if(p[3]<5){c.fillStyle='#f2f2f2';c.beginPath();c.arc(x,y,8,0,7);c.fill()}"

    // leaning or fallen pin: thick line from the base toward the head
    "else{c.strokeStyle=p[3]>45?'#8b93a7':'#f2f2f2';c.lineCap='round';c.lineWidth=13;c.beginPath();c.moveTo(x,y);c.lineTo(x+L*Math.cos(dr),y-L*Math.sin(dr));c.stroke()}"

    // red neck mark at the head end, pin number
    "c.fillStyle='#c0392b';c.beginPath();c.arc(x+L*Math.cos(dr)*.75,y-L*Math.sin(dr)*.75,3,0,7);c.fill();c.fillStyle='#11141a';c.font='bold 10px system-ui';c.textAlign='center';c.fillText(k+1,x,y+4)});"

    // ---- ball path so far, ball, and the movement arrow ----
    "if(S){const F=RP.F;c.lineWidth=3;for(let i=1;i<=S.idx;i++){const a=F[i-1].b,b=F[i].b;c.strokeStyle=PHC[b[4]]||'#fff';"

    // path piece on the lane strip (stops at 18 m) and in the zoom (from 17.95 m)
    "if(b[1]<=18){c.beginPath();c.moveTo(SX(a[0]),SY(a[1]));c.lineTo(SX(b[0]),SY(b[1]));c.stroke()}if(b[1]>=17.95){c.beginPath();c.moveTo(ZX(a[0]),ZY(Math.max(a[1],17.95)));c.lineTo(ZX(b[0]),ZY(b[1]));c.stroke()}}"

    // the ball and its arrow, in whichever part it is in
    "const bl=S.ball,inZ=bl[1]>=17.95,X=inZ?ZX(bl[0]):SX(bl[0]),Y=inZ?ZY(bl[1]):SY(bl[1]),len=12+bl[3]*5,col=PHC[bl[4]]||'#fff';"

    // ball
    "c.fillStyle='#2f4fa8';c.strokeStyle='#9fb3ff';c.lineWidth=2;c.beginPath();c.arc(X,Y,inZ?BR*190:7,0,7);c.fill();c.stroke();"

    // arrow along the direction of travel (stretched sideways on the strip so it matches the drawing)
    "const ax=Math.sin(S.dir)*(inZ?1:165/35),ay=Math.cos(S.dir),m=Math.hypot(ax,ay),ux=ax/m,uy=ay/m,ex=X+ux*len,ey=Y-uy*len;arrow(c,X,Y,ex,ey,col)}}"

    // draws an arrow from (x1,y1) to (x2,y2)
    "function arrow(c,x1,y1,x2,y2,col){const a=Math.atan2(y2-y1,x2-x1);c.strokeStyle=col;c.fillStyle=col;c.lineWidth=3;c.beginPath();c.moveTo(x1,y1);c.lineTo(x2,y2);c.stroke();c.beginPath();c.moveTo(x2,y2);c.lineTo(x2-10*Math.cos(a-.45),y2-10*Math.sin(a-.45));c.lineTo(x2-10*Math.cos(a+.45),y2-10*Math.sin(a+.45));c.fill()}"

    // regulation pin outline (same as the Pico): heights (m) and radii (m) from base to head; 4.766 in wide at the belly
    "const PROF=[[0,.0258],[.02,.036],[.06,.052],[.114,.06053],[.17,.054],[.22,.036],[.255,.023],[.29,.026],[.33,.032],[.365,.026],[.381,.005]];"

    // front view: a camera behind the ball looking down the lane (it follows the ball, then stops 3.3 m before the pins)
    "function drawFront(S){const cv=$('front'),c=fitCv(cv),k=cv.height/620,W=cv.width/k,H=620,FL=820;c.setTransform(k,0,0,k,0,0);const by=S?S.ball[1]:0,cy=Math.max(-3,Math.min(LL-3.3,by-4.5)),cz=1.05,ty=cy+8;"

    // camera direction: forward (in the y-z plane) and up
    "const fz=-cz,fy=ty-cy,fm=Math.hypot(fy,fz),f=[0,fy/fm,fz/fm],u=[0,-f[2],f[1]];"

    // world point -> screen point (null if behind the camera)
    "const P=(x,y,z)=>{const d=[x,y-cy,z-cz],zc=d[1]*f[1]+d[2]*f[2];if(zc<0.15)return null;return[W/2+FL*x/zc,H*0.42-FL*(d[1]*u[1]+d[2]*u[2])/zc,zc]};"

    // sky/back wall, then the floor area
    "const g=c.createLinearGradient(0,0,0,H);g.addColorStop(0,'#0b0d12');g.addColorStop(1,'#1a1e27');c.fillStyle=g;c.fillRect(0,0,W,H);"

    // fills a flat shape on the floor given its corners
    "const poly=(pts,col)=>{const q=pts.map(p=>P(p[0],p[1],p[2]||0));if(q.some(v=>!v))return;c.fillStyle=col;c.beginPath();q.forEach((v,i)=>i?c.lineTo(v[0],v[1]):c.moveTo(v[0],v[1]));c.fill()};"

    // near edge of what is drawn (just in front of the camera)
    "const y0=Math.max(cy+0.4,-5);"

    // approach in front of the foul line, with its 12 ft and 15 ft dots
    "if(y0<0){poly([[-HW,y0],[HW,y0],[HW,0],[-HW,0]],'#e3c08a');APB.forEach(b=>{const x=-HW+(b-0.5)*BW;[AP12,AP15].forEach(y=>{if(y>y0)poly([[x-.012,y-.012],[x+.012,y-.012],[x+.012,y+.012],[x-.012,y+.012]],'#3a2208')})})}"

    // gutters, lane, oil, deck, pit
    "poly([[-KX,y0],[KX,y0],[KX,DE],[-KX,DE]],'#262b36');poly([[-HW,Math.max(y0,0)],[HW,Math.max(y0,0)],[HW,DE],[-HW,DE]],'#c79a5b');if(y0<OIL)poly([[-HW,Math.max(y0,0)],[HW,Math.max(y0,0)],[HW,OIL],[-HW,OIL]],'rgba(120,170,255,.18)');poly([[-KX,DE],[KX,DE],[KX,DE+1.2],[-KX,DE+1.2]],'#050608');"

    // kickback walls beside the pin deck
    "poly([[KX,LL-0.6,0],[KX,DE,0],[KX,DE,0.7],[KX,LL-0.6,0.7]],'#2a303d');poly([[-KX,LL-0.6,0],[-KX,DE,0],[-KX,DE,0.7],[-KX,LL-0.6,0.7]],'#2a303d');"

    // board lines every 5 boards
    "c.strokeStyle='rgba(60,35,10,.35)';c.lineWidth=1;for(let b=5;b<39;b+=5){const x=-HW+b*BW,a=P(x,Math.max(y0,0),0),e=P(x,DE,0);if(a&&e){c.beginPath();c.moveTo(a[0],a[1]);c.lineTo(e[0],e[1]);c.stroke()}}"

    // foul line and aiming arrows when visible
    "const f1=P(-HW,0,0),f2=P(HW,0,0);if(f1&&f2){c.strokeStyle='#c0392b';c.lineWidth=3;c.beginPath();c.moveTo(f1[0],f1[1]);c.lineTo(f2[0],f2[1]);c.stroke()}for(let b=5;b<39;b+=5){const x=-HW+b*BW;poly([[x,4.75],[x-.02,4.45],[x+.02,4.45]],'#3a2208')}"

    // ball path so far, painted on the lane
    "if(S){c.lineWidth=3;for(let i=1;i<=S.idx;i++){const a=RP.F[i-1].b,b=RP.F[i].b;if(b[1]<y0)continue;const p1=P(a[0],Math.max(a[1],y0),0),p2=P(b[0],b[1],0);if(p1&&p2){c.strokeStyle=PHC[b[4]]||'#fff';c.beginPath();c.moveTo(p1[0],p1[1]);c.lineTo(p2[0],p2[1]);c.stroke()}}}"

    // things to draw, far ones first: pins and the ball
    "const items=[];(S?S.pins:rackPins(G.gk)).forEach((p,k)=>{if(p[2]<-0.9)return;const q=P(p[0],p[1],0);if(q)items.push({z:q[2],k,p})});"

    // the ball (with its depth)
    "if(S){const bl=S.ball,q=P(bl[0],bl[1],bl[2]);if(q)items.push({z:q[2],ball:bl,q})}"

    // far to near
    "items.sort((a,b)=>b.z-a.z).forEach(it=>{if(it.ball)drawBall3(c,it,P,FL);else drawPin3(c,it.p,P,FL)});"

    // movement arrow on the lane ahead of the ball
    "if(S&&S.ball[1]<DE){const bl=S.ball,L=0.6+bl[3]*0.12,a=P(bl[0],bl[1]+BR,0),e=P(bl[0]+Math.sin(S.dir)*L,bl[1]+Math.cos(S.dir)*L,0);if(a&&e)arrow(c,a[0],a[1],e[0],e[1],PHC[bl[4]]||'#fff')}"

    // top-left readout: phase, speed and distance
    "if(S&&S.ball[1]<LL&&S.ball[4]!=3){c.fillStyle='rgba(10,12,16,.6)';c.fillRect(W-156,14,140,42);c.fillStyle='#e6e9ef';c.font='600 22px system-ui';c.textAlign='right';c.fillText((S.ball[3]*2.237).toFixed(1)+' mph',W-28,43)}"

    // result in big letters once the playback has finished
    "drawDeck(c);if(RP&&RP.done){c.textAlign='center';c.font='800 64px system-ui';c.fillStyle='rgba(0,0,0,.6)';c.fillText(RP.title,W/2+3,H*0.22+3);c.fillStyle='#f2c94c';c.fillText(RP.title,W/2,H*0.22);if(RP.sub){c.font='600 24px system-ui';c.fillStyle='rgba(0,0,0,.6)';c.fillText(RP.sub,W/2+2,H*0.22+44);c.fillStyle='#e6e9ef';c.fillText(RP.sub,W/2,H*0.22+42)}}}"

    // draws the ball as a shaded sphere
    "function drawBall3(c,it,P,FL){const q=it.q,r=BR*FL/q[2];const g=c.createRadialGradient(q[0]-r*.35,q[1]-r*.35,r*.1,q[0],q[1],r);g.addColorStop(0,'#6f8fe8');g.addColorStop(1,'#1d2f6e');c.fillStyle=g;c.beginPath();c.arc(q[0],q[1],r,0,7);c.fill()}"

    // draws one pin from its base position, tilt and lean direction, using the real pin outline
    "function drawPin3(c,p,P,FL){const tl=p[3]*Math.PI/180,dr=p[4]*Math.PI/180,ax=[Math.sin(tl)*Math.cos(dr),Math.sin(tl)*Math.sin(dr),Math.cos(tl)];"

    // points along the pin's axis on screen, with their screen radius
    "const pts=PROF.map(([s,r])=>{const q=P(p[0]+ax[0]*s,p[1]+ax[1]*s,Math.max(0,p[2])+ax[2]*s);return q?[q[0],q[1],r*FL/q[2]]:null});if(pts.some(v=>!v))return;"

    // screen direction of the axis, and the direction across it
    "const dx=pts[pts.length-1][0]-pts[0][0],dy=pts[pts.length-1][1]-pts[0][1],m=Math.hypot(dx,dy)||1,nx=-dy/m,ny=dx/m;"

    // outline: up one side, down the other
    "c.fillStyle=p[3]>45?'#c9ccd3':'#f4f4f4';c.strokeStyle='#8b93a7';c.lineWidth=1;c.beginPath();pts.forEach((q,i)=>{const x=q[0]+nx*q[2],y=q[1]+ny*q[2];i?c.lineTo(x,y):c.moveTo(x,y)});for(let i=pts.length-1;i>=0;i--){const q=pts[i];c.lineTo(q[0]-nx*q[2],q[1]-ny*q[2])}c.closePath();c.fill();c.stroke();"

    // two red stripes around the neck
    "c.strokeStyle='#c0392b';[5,6].forEach(i=>{const q=pts[i];c.lineWidth=Math.max(1,q[2]*0.5);c.beginPath();c.moveTo(q[0]+nx*q[2],q[1]+ny*q[2]);c.lineTo(q[0]-nx*q[2],q[1]-ny*q[2]);c.stroke()})}"

    // pins that touch each other in the rack (to tell a split from a normal leave)
    "const ADJ=[[0,1],[0,2],[1,2],[1,3],[1,4],[2,4],[2,5],[3,4],[4,5],[3,6],[3,7],[4,7],[4,8],[5,8],[5,9],[6,7],[7,8],[8,9]];"

    // name for the result: strike, gutter, split or the pins left
    "function resultTitle(res){const rk=rkOf(res),st=[];for(let k=0;k<10;k++)if(res.stand&rk&(1<<k))st.push(k);const down=pc(rk)-st.length,full=rk===1023;if(!st.length)return[full?'STRIKE':'SPARE',''];if(res.g)return['GUTTER BALL',full?'':leaveTxt(rk)+' still standing'];"

    // groups of touching standing pins
    "const grp=st.map(k=>k);const find=k=>grp[st.indexOf(k)]===k?k:find(grp[st.indexOf(k)]);ADJ.forEach(([a,b])=>{if(st.includes(a)&&st.includes(b)){const ra=find(a),rb=find(b);if(ra!==rb)grp[st.indexOf(rb)]=ra}});const groups=new Set(st.map(find)).size;"

    // the title and the pins left: a spare ball shows the count (or miss); a first ball shows split or the count
    "const leave=st.map(k=>k+1).join('-');if(!full)return[down?down+' PIN'+(down>1?'S':''):'MISS',leave+' left'];return[(!(res.stand&1)&&groups>1?'SPLIT':down+' PIN'+(down>1?'S':'')),leave+' left']}"

    // little pin diagram in the throw panel (standing = white, down = grey)
    "function drawPinDiag(stand){const c=$('pind').getContext('2d'),W=220,H=150;c.clearRect(0,0,W,H);SPOT.forEach((s,k)=>{const x=W/2+s[0]*200,y=H-22-s[1]*140,up=stand===null||(stand&(1<<k));c.fillStyle=up?'#f4f4f4':'#3a4152';c.beginPath();c.arc(x,y,14,0,7);c.fill();c.fillStyle=up?'#11141a':'#8b93a7';c.font='bold 12px system-ui';c.textAlign='center';c.fillText(k+1,x,y+4)})}"

    // throw panel numbers: launch, live ball, and the results once known
    "function drawThrowInfo(S){const R=RP||LRP;if(!R){$('thr').innerHTML='<tr><td class=lab>No throw yet. Swing and let go of the grip.</td></tr>';drawPinDiag(null);return}const L=R.L,r=R.done?R.res:null,side=v=>Math.abs(v)<.05?'':(v>0?' right':' left');"

    // launch rows
    "let h=`<tr><td>Launch speed</td><td>${L.mph.toFixed(1)} mph</td></tr><tr><td>Launch angle</td><td>${Math.abs(L.ang).toFixed(1)}°${side(L.ang)}</td></tr><tr><td>Start board</td><td>${L.sb}</td></tr><tr><td>Rev rate</td><td>${L.rpm.toFixed(0)} rpm</td></tr><tr><td>Axis rotation</td><td>${L.axis.toFixed(0)}°${L.axis<0?' (backup)':''}</td></tr><tr><td>Release pitch / loft</td><td>${L.pitch>0?'+':''}${(L.pitch||0).toFixed(0)}° / ${(L.loft||0).toFixed(1)} ft${L.pitch<-5?' (dropped early)':''}</td></tr>`;"

    // live rows while rolling
    "if(S&&RP&&!RP.done){const bl=S.ball;h+=`<tr><td>Phase</td><td style='color:${PHC[bl[4]]}'>${bl[1]>LL-0.4&&bl[4]!=3?'PIN ACTION':PHN[bl[4]]}</td></tr><tr><td>Ball speed</td><td>${(bl[3]*2.237).toFixed(1)} mph</td></tr>`}"

    // result rows
    "if(r){h+=r.g?`<tr><td>Result</td><td>Gutter</td></tr>`:`<tr><td>Breakpoint</td><td>board ${r.bp.toFixed(1)}</td></tr><tr><td>Hook</td><td>${r.hk.toFixed(1)} boards</td></tr><tr><td>Entry</td><td>board ${r.eb.toFixed(1)} at ${Math.abs(r.ea).toFixed(1)}°, ${r.ev.toFixed(1)} mph</td></tr>`}"

    // show it, and the pin diagram
    "$('thr').innerHTML=h;drawPinDiag(r?r.stand:null)}"

    // playback: runs every screen frame; plays the frames in real time (50 per second) as they arrive
    "function drawReplay(now){let S=null;if(RP&&RP.done&&now-RP.doneT>3500){LRP=RP;RP=null;renderBoard()}if(RP&&RP.F.length){"

    // start once a few frames are buffered (or the whole throw is in)
    "if(!RP.started&&(RP.F.length>=10||RP.res)){RP.started=true;RP.t0=now}"

    // playback position in frames; wait (pause the clock) if the next frames have not arrived yet
    "if(RP.started){let ft=(now-RP.t0)/20;const have=RP.F.length-1;if(ft>have&&!RP.res){RP.t0=now-have*20;ft=have}ft=Math.min(ft,have);S=stateAt(ft);"

    // reached the end with results in: show them once
    "if(RP.res&&ft>=have&&!RP.done){RP.done=true;[RP.title,RP.sub]=resultTitle(RP.res);RP.doneT=now;setGame(RP.res);$('rpres').textContent=RP.title+(RP.sub?' · '+RP.sub:'');const cell=$('pins'+RP.L.n);if(cell)cell.textContent=RP.res.g?'0 (gutter)':(pc(rkOf(RP.res))-pc(RP.res.stand&rkOf(RP.res)))+'';drawThrowInfo(S)}}}"

    // draw both views every frame; the info table a few times a second
    "drawBird(S);drawFront(S);if(S&&!RP.done&&Math.floor(now/200)!==RP.lastInfo){RP.lastInfo=Math.floor(now/200);drawThrowInfo(S)}}"

    // stance settings: send them to the Pico (it uses them for the next throw)
    "function sendSet(){const q=`h=${$('lefty').checked?1:0}&sb=${$('sb').value}&tb=${$('tb').value}&m=${$('mode').value}`;$('sbv').textContent=$('sb').value;$('tbv').textContent=$('tb').value;try{localStorage.setItem('pb_set2',q)}catch(e){}fetch('/set?'+q).catch(()=>{})}"

    // restore saved stance settings in this browser
    "try{const q=new URLSearchParams(localStorage.getItem('pb_set2')||'');if(q.get('sb'))$('sb').value=q.get('sb');if(q.get('tb'))$('tb').value=q.get('tb');if(q.get('m'))$('mode').value=q.get('m')}catch(e){}"

    // any change -> send to the Pico
    "['sb','tb','mode','lefty'].forEach(id=>$(id).addEventListener('input',sendSet));$('lefty').addEventListener('change',sendSet);"

    // draw the empty views and info once at the start
    "drawThrowInfo();"

    // open the live stream from the Pico (and its replay messages); nothing for 3 s: open a fresh one
    "let es=null,EST=0;function esOpen(){if(es)es.close();EST=performance.now();es=new EventSource('/events');es.onmessage=e=>show(JSON.parse(e.data));es.addEventListener('rs',e=>onRS(JSON.parse(e.data)));es.addEventListener('rf',e=>onRF(JSON.parse(e.data)));es.addEventListener('re',e=>onRE(JSON.parse(e.data)));es.onerror=()=>{$('conn').textContent='reconnecting';linkSet('off')}}esOpen();setInterval(()=>{if(performance.now()-Math.max(window._lastMsg||0,EST)>3000)esOpen()},1000);"

    // the header's connection status (same words and colors as the console): good, poor or disconnected
    "function linkSet(k){const c=k==='good'?'#3ddc84':k==='poor'?'#e0a030':'#ff4d5e';$('dot').style.background=c;$('dot').style.color=c;$('dott').style.color=c;$('dott').textContent='Connection Status: '+(k==='good'?'Good':k==='poor'?'Poor':'Disconnected')}"

    // nothing heard for 3 s: disconnected
    "setInterval(()=>{if(window._lastMsg&&performance.now()-window._lastMsg>3000)linkSet('off')},1000);"

    // end of the page
    "</script></body></html>";

// ====================== WEB SERVER (HTTP on port 80) ===================================

// the browser connection that receives live events 
static struct tcp_pcb *sse_pcb = NULL;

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

        // no room at all -> wait for the browser to confirm earlier pieces
        if (len == 0) break;

        // queue this piece (lwIP copies it into its own memory)
        if (tcp_write(job->pcb, PAGE + job->sent, (u16_t)len, TCP_WRITE_FLAG_COPY) != ERR_OK) break;

        // count it as sent
        job->sent += len;
    }

    // push the queued pieces onto the network
    tcp_output(job->pcb);

    // whole page queued -> close (lwIP finishes sending first) and free the slot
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

        // keep the connection open
        return ERR_OK;
    }

    // the page sends the stance settings: /set?h=0&sb=16&tb=10&m=0
    if (strncmp(req, "GET /set?", 9) == 0) {
        // find each setting in the request text
        char *v;

        // handedness
        if ((v = strstr(req, "h=")) != NULL) set_lefty = atoi(v + 2) ? 1 : 0;

        // start board (kept on the lane)
        if ((v = strstr(req, "sb=")) != NULL) { int b = atoi(v + 3); if (b >= 1 && b <= 39) set_start_board = b; }

        // target board on the arrows
        if ((v = strstr(req, "tb=")) != NULL) { int b = atoi(v + 3); if (b >= 1 && b <= 39) set_target_board = b; }

        // realistic or casual
        if ((v = strstr(req, "m=")) != NULL) set_casual = atoi(v + 2) ? 1 : 0;

        // short "ok" reply
        static const char ok2[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";

        // send it
        tcp_write(pcb, ok2, sizeof ok2 - 1, TCP_WRITE_FLAG_COPY);

        // close the connection
        tcp_close(pcb);

        // done
        return ERR_OK;
    }

    // the page's "New game" button asks for /new
    if (strncmp(req, "GET /new", 8) == 0) {
        // only between balls (a ball still rolling would land in the new game)
        if (!g_pending) game_new();

        // short "ok" reply
        static const char ok3[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";

        // send it
        tcp_write(pcb, ok3, sizeof ok3 - 1, TCP_WRITE_FLAG_COPY);

        // close the connection
        tcp_close(pcb);

        // done
        return ERR_OK;
    }

    // the page's "Recalibrate" button asks for /cal
    if (strncmp(req, "GET /cal", 8) == 0) {
        // tell the main loop to restart calibration (it owns the state machine)
        cal_request = true;

        // short "ok" reply
        static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";

        // send it
        tcp_write(pcb, ok, sizeof ok - 1, TCP_WRITE_FLAG_COPY);

        // close the connection
        tcp_close(pcb);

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

        // all slots busy (very unlikely) -> just close; the browser can refresh
        tcp_close(pcb);

        // done
        return ERR_OK;
    }

    // anything else (e.g. /favicon.ico) -> "not found"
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

    // send small packets immediately (no waiting to bundle them) for live updates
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

// sends one JSON frame with the current swing data to the open browser
static void web_push(void) {
    // nobody watching -> nothing to do
    if (sse_pcb == NULL) return;

    // buffer for one "data: {...}\n\n" message
    char msg[520];

    // the balls rolled so far, as text
    char rolls[72]; game_rolls_str(rolls, sizeof rolls);

    // build a small JSON frame (only what the page shows; small frames = less lag)
    int n = snprintf(msg, sizeof msg,
        "data: {\"t\":%lu,\"st\":%d,\"cs\":%d,\"cd\":%d,\"ca\":%.0f,\"arm\":%.2f,\"cap\":%d,\"grip\":%d,"
        "\"sw\":%.0f,\"ang\":%.1f,\"hm\":%.1f,\"wa\":%.1f,\"wrate\":%.0f,\"n\":%d,"
        "\"lv\":%d,\"lh\":%.1f,\"lp\":%.1f,\"lb\":%.0f,\"la\":%.0f,\"lw\":%.0f,\"tw\":%.0f,\"hard\":%d,"
        "\"gid\":%d,\"gf\":%d,\"gb\":%d,\"gk\":%d,\"go\":%d,\"gp\":%d,\"gr\":\"%s\"}\n\n",
        (unsigned long)to_ms_since_boot(get_absolute_time()), state, cal_msg, cal_done ? 1 : 0, cal_angle, arm_m, capturing ? cap_n : 0, grip ? 1 : 0,
        w_L, arm_angle, hand_mph, wrist_turn, w_A, throws,
        last_verdict, last_hand, last_peak, last_back, last_rel_angle, last_wrist, last_twist, last_hard ? 1 : 0,
        g_id, g_frame, g_ball, g_rack, g_over, g_pending, rolls);

    // lwIP must not be used by the network code at the same moment: take the lock
    cyw43_arch_lwip_begin();

    // "newest data wins": only send if at most 1 earlier frame is still waiting for the laptop.
    // if Wi-Fi hiccups we skip frames instead of piling them up (piling up = seconds of lag)
    if (tcp_sndbuf(sse_pcb) > n && tcp_sndqueuelen(sse_pcb) < 2) {
        // queue the message (copied, because msg is a local buffer)
        tcp_write(sse_pcb, msg, n, TCP_WRITE_FLAG_COPY);

        // send it now
        tcp_output(sse_pcb);
    }

    // release the lock
    cyw43_arch_lwip_end();
}

// buffer for one replay message (static: too big for the small stack)
static char rp_buf[1500];

// sends one replay message (start, a few frames, or end); returns true if something was sent
static bool replay_push(void) {
    // nobody watching or nothing to send
    if (sse_pcb == NULL || rp_state == 0) return false;

    // length of the message being built
    int n = 0;

    // frames this message will cover (only used for frame messages)
    int nf = 0;

    // 1) replay start: the launch numbers
    if (rp_state == 1) {
        // event name "rs", then the launch as JSON
        n = snprintf(rp_buf, sizeof rp_buf, "event: rs\ndata: {\"n\":%d,\"sb\":%.0f,\"ang\":%.2f,\"mph\":%.1f,\"rpm\":%.0f,\"axis\":%.0f,\"lefty\":%d,\"casual\":%d,\"pitch\":%.0f,\"loft\":%.1f,\"rk\":%d}\n\n",
                     throws, ln_board, ln_angle, ln_mph, ln_rpm, ln_axis, set_lefty, set_casual, ln_pitch, ln_loft, g_sim_rack);
    }

    // 2) frames: up to 4 at a time
    else if (rp_state == 2) {
        // frames ready on core 1
        int avail = sim_frames;

        // nothing new yet: if the simulation is finished, move on to the end message
        if (rp_sent >= avail) { if (sim_done) rp_state = 3; return false; }

        // read the frame data only after seeing the count (pairs with core 1's barrier)
        __sync_synchronize();

        // start of the message: event name "rf", index of the first frame
        n = snprintf(rp_buf, sizeof rp_buf, "event: rf\ndata: {\"i\":%d,\"f\":[", rp_sent);

        // add up to 4 frames
        for (int f = rp_sent; f < avail && nf < 4; f++, nf++) {
            // ball: x, y, z (mm), speed (cm/s), phase
            n += snprintf(rp_buf + n, sizeof rp_buf - n, "%s\"%d,%d,%d,%d,%d", nf ? "," : "", fr_ball[f].x, fr_ball[f].y, fr_ball[f].z, fr_ball[f].v, fr_ball[f].ph);

            // pins (only once the pin action has started): x, y, z (mm), tilt (0.1 deg), lean direction (deg)
            if (fr_has_pins[f]) for (int k = 0; k < 10; k++) n += snprintf(rp_buf + n, sizeof rp_buf - n, "%c%d,%d,%d,%d,%d", k ? ';' : '|', fr_pin[f][k].x, fr_pin[f][k].y, fr_pin[f][k].z, fr_pin[f][k].tilt, fr_pin[f][k].dir);

            // close this frame's string
            n += snprintf(rp_buf + n, sizeof rp_buf - n, "\"");
        }

        // close the message
        n += snprintf(rp_buf + n, sizeof rp_buf - n, "]}\n\n");
    }

    // 3) replay end: the results
    else if (rp_state == 3) {
        // mirror sign for left-handers so "+" is always toward the throwing-hand side's opposite
        float sg = set_lefty ? -1.0f : 1.0f;

        // the result must be in the game first (the main loop adds it as soon as core 1 finishes)
        if (g_pending) return false;

        // the balls rolled so far, as text
        char rolls[72]; game_rolls_str(rolls, sizeof rolls);

        // event name "re", then the results and the updated game as JSON
        n = snprintf(rp_buf, sizeof rp_buf, "event: re\ndata: {\"stand\":%d,\"rk\":%d,\"eb\":%.1f,\"ea\":%.1f,\"ev\":%.1f,\"hk\":%.1f,\"bp\":%.1f,\"g\":%d,\"nf\":%d,"
                     "\"gid\":%d,\"gf\":%d,\"gb\":%d,\"gk\":%d,\"go\":%d,\"gr\":\"%s\"}\n\n",
                     res_standing & g_sim_rack, g_sim_rack, 20.0f - res_entry_x * sg / BOARD_W, res_entry_ang * sg, res_entry_v * 2.237f, res_hook_boards, 20.0f - res_break_x * sg / BOARD_W, res_gutter, sim_frames,
                     g_id, g_frame, g_ball, g_rack, g_over, rolls);
    }

    // nothing built
    if (n <= 0) return false;

    // result of the send
    err_t e = ERR_MEM;

    // lwIP must not be used by the network code at the same moment: take the lock
    cyw43_arch_lwip_begin();

    // only send if the last messages have mostly gone out (keeps lwIP's small memory from filling up)
    if (tcp_sndbuf(sse_pcb) > n && tcp_sndqueuelen(sse_pcb) < 2) {
        // queue the message (copied)
        e = tcp_write(sse_pcb, rp_buf, n, TCP_WRITE_FLAG_COPY);

        // send it now
        if (e == ERR_OK) tcp_output(sse_pcb);
    }

    // release the lock
    cyw43_arch_lwip_end();

    // not sent: try the same thing again next time
    if (e != ERR_OK) return false;

    // sent: move the replay along
    if (rp_state == 1) rp_state = 2; else if (rp_state == 2) rp_sent += nf; else if (rp_state == 3) rp_state = 0;

    // done
    return true;
}

// ====================== WI-FI ACCESS POINT ===================================

// turns on Wi-Fi and creates the "PicoBowl" network at 192.168.AP_SUBNET.1
static bool wifi_start(void) {

    // start the Wi-Fi chip; non-zero means it failed
    if (cyw43_arch_init()) return false;

    // join the console's network as the BOWLING controller 
    ctl_begin(CTL_BOWL, true);

    // start the web server (the console's screem shows this page while bowling)
    cyw43_arch_lwip_begin(); web_start(); cyw43_arch_lwip_end();

    // success
    return true;
}

// ====================== MAIN ===================================
int main(void) {

    // start USB serial so printf works 
    stdio_init_all();

    // give the serial monitor a moment to connect
    sleep_ms(1500);

    // debug, say "hello"
    printf("\nPicoBowl v2 (calibration + lane sim) starting\n");

    // set up the grip button pin
    gpio_init(PIN_GRIP);

    // it is an input
    gpio_set_dir(PIN_GRIP, GPIO_IN);

    // pull it up so it reads 1 when not pressed and 0 when pressed 
    gpio_pull_up(PIN_GRIP);

    // set up the (optional) IMU interrupt pin as an input so it never fights the IMU
    gpio_init(PIN_INT);

    // it is an input
    gpio_set_dir(PIN_INT, GPIO_IN);

    // start Wi-Fi first (also enables the on-board LED); stop with a fast blink if it fails
    if (!wifi_start()) { printf("Wi-Fi failed to start\n"); while (true) tight_loop_contents(); }

    // find and configure the IMU
    imu_ok = imu_init();

    // report the result
    printf(imu_ok ? "IMU found\n" : "IMU NOT found: check SDA (pin 16), SCL (pin 17), VIN (pin 36), GND\n");

    // measure the gyro offsets (hold the pad still) if the IMU is there
    if (imu_ok) imu_calibrate();

    // start core 1: it waits for throws and runs the bowling physics
    multicore_launch_core1(core1_main);

    // then walk the player through the 3 calibration steps on the web page
    cal_start();

    // next time the loop should run
    absolute_time_t next = get_absolute_time();

    // counts samples, used to send every 4th one to the browser
    uint32_t tick = 0;

    // ====================== MAIN LOOP: 100 times per second ===================================

    while (true) {

        // schedule the next sample 10 ms after the last one (keeps timing exact)
        next = delayed_by_us(next, LOOP_US);

        // sleep until then (Wi-Fi keeps running in the background)
        sleep_until(next);

        // the console link: hello, stick and buttons to the console, its answers
        ctl_poll();

        // read the IMU; if it fails, mark it missing
        if (imu_ok && !imu_sample()) imu_ok = false;

        // keep the gyro's zero correct (learns it whenever the pad is steady)
        if (imu_ok) gyro_zero_update();

        // update the pad's 3-D orientation (gyro + gravity)
        if (imu_ok) attitude_update();

        // read and debounce the grip button
        grip_update();

        // the grip only counts while the console is running bowling (menu OK presses don't count)
        if (imu_ok) { if (ctl_game() == 1) swing_update(); else grip_prev = true; }

        // a ball has finished on core 1: add it to the game (before the replay's end message goes out)
        if (g_pending && sim_done) {
            
            // read core 1's results only after seeing that it is done
            __sync_synchronize();

            // pins still standing out of the ones that were on the deck
            int st = res_standing & g_sim_rack;

            // pins knocked down = pins on the deck - pins still standing; then work out the next ball
            game_apply(pin_count(g_sim_rack) - pin_count(st), st);

            // the ball is in the game now
            g_pending = 0;

            // show it on the serial monitor
            game_print();
        }

        // every 4th sample, send the live data to the browser (25 times per second)
        if (++tick % PUSH_EVERY == 0) web_push();

        // every other sample in between, send the next piece of the replay (if one is running)
        else if (tick % 2 == 0) replay_push();
    }
}
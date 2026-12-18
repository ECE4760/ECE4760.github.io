#include "ppg_bridge.h"

#include "pico/time.h"
#include "MAX30105.h"

namespace {
MAX30105 sensor;
TwoWire ppg_wire(i2c0, 12, 13);
bool initialized;

constexpr uint64_t kSamplePeriodUs = 1000000u / PPG_SAMPLE_RATE_HZ;
}

bool ppg_init(unsigned int sda_pin, unsigned int scl_pin)
{
    ppg_wire.setPins(sda_pin, scl_pin);
    initialized = sensor.begin(ppg_wire, I2C_SPEED_FAST);
    if (!initialized) {
        return false;
    }

    // LED current 0x1F, no averaging, red + IR, 100 samples/s,
    // 411 us pulse (18-bit), 4096 nA full scale.
    sensor.setup(0x1F, 1, 2, PPG_SAMPLE_RATE_HZ, 411, 4096);
    while (sensor.available()) {
        sensor.nextSample();
    }
    return true;
}

int ppg_poll(ppg_sample_t *out, int max_out)
{
    if (!initialized || out == nullptr || max_out <= 0) {
        return 0;
    }

    // check() copies every new FIFO sample into the driver's software ring,
    // which holds at most STORAGE_SIZE - 1 unread samples.
    const int pending = sensor.available();
    const int read = sensor.check();
    if (pending + read > STORAGE_SIZE - 1) {
        while (sensor.available()) {
            sensor.nextSample();
        }
        return -1;
    }

    // The newest sample was taken roughly now; earlier ones are one sample
    // period apart.
    const uint64_t now_us = time_us_64();
    const int avail = sensor.available();

    int n = 0;
    while (sensor.available() && n < max_out) {
        // This driver writes after advancing head, so advance tail first.
        sensor.nextSample();
        out[n].t_us = now_us - (uint64_t)(avail - 1 - n) * kSamplePeriodUs;
        out[n].red = sensor.getFIFORed();
        out[n].ir = sensor.getFIFOIR();
        ++n;
    }
    return n;
}

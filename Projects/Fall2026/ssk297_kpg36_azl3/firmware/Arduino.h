// Minimal Arduino.h stand-in for the Raspberry Pi Pico SDK.
// Provides only what the SparkFun MAX3010x library uses:
// boolean, byte, millis(), delay(), min()/max() and memcpy().
#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <algorithm>

#include "pico/stdlib.h"

typedef bool    boolean;
typedef uint8_t byte;

static inline unsigned long millis(void) { return to_ms_since_boot(get_absolute_time()); }
static inline unsigned long micros(void) { return (unsigned long)time_us_64(); }
static inline void delay(unsigned long ms) { sleep_ms(ms); }
static inline void delayMicroseconds(unsigned int us) { sleep_us(us); }

// Arduino defines min/max as macros; std::min/max avoid breaking other C++ headers.
using std::min;
using std::max;

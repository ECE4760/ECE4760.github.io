// Minimal Arduino Wire (TwoWire) on top of the Pico SDK's hardware/i2c.h.
// Implements the calls the SparkFun MAX3010x library makes:
// begin, setClock, beginTransmission, write, endTransmission,
// requestFrom, available, read.
#pragma once

#include <cstdint>
#include <cstddef>
#include "hardware/i2c.h"

// Default bus/pins for the global `Wire` object. With the right PICO_BOARD
// (e.g. sparkfun_promicro_rp2350, sparkfun_thingplus_rp2350) these resolve
// to the Qwiic connector. Override with compile definitions if needed.
#ifndef WIRE_I2C_INDEX
  #ifdef PICO_DEFAULT_I2C
    #define WIRE_I2C_INDEX PICO_DEFAULT_I2C
  #else
    #define WIRE_I2C_INDEX 0
  #endif
#endif
#ifndef WIRE_SDA_PIN
  #ifdef PICO_DEFAULT_I2C_SDA_PIN
    #define WIRE_SDA_PIN PICO_DEFAULT_I2C_SDA_PIN
  #else
    #define WIRE_SDA_PIN 4
  #endif
#endif
#ifndef WIRE_SCL_PIN
  #ifdef PICO_DEFAULT_I2C_SCL_PIN
    #define WIRE_SCL_PIN PICO_DEFAULT_I2C_SCL_PIN
  #else
    #define WIRE_SCL_PIN 5
  #endif
#endif

#ifndef WIRE_BUFFER_SIZE
  #define WIRE_BUFFER_SIZE 64   // SparkFun reads the FIFO in chunks of <= 32 bytes
#endif

class TwoWire {
public:
    TwoWire(i2c_inst_t *inst, unsigned int sda_pin, unsigned int scl_pin);

    void begin(void);                       // init the I2C block + pins (100 kHz)
    void end(void);
    void setClock(uint32_t hz);
    void setPins(unsigned int sda_pin, unsigned int scl_pin);  // call before begin()
    void setTimeout(uint32_t timeout_us) { _timeout_us = timeout_us; }

    void    beginTransmission(uint8_t address);
    size_t  write(uint8_t data);
    size_t  write(const uint8_t *data, size_t len);
    // Arduino return codes: 0 ok, 1 too long, 2 NACK on address, 4 other, 5 timeout
    uint8_t endTransmission(bool sendStop = true);

    uint8_t requestFrom(uint8_t address, size_t quantity, bool sendStop = true);
    int     available(void);
    int     read(void);
    int     peek(void);

    i2c_inst_t *instance(void) const { return _i2c; }

private:
    i2c_inst_t  *_i2c;
    unsigned int _sda, _scl;
    uint32_t     _baud = 100000;
    uint32_t     _timeout_us = 25000;

    uint8_t _txAddr = 0;
    uint8_t _txBuf[WIRE_BUFFER_SIZE];
    size_t  _txLen = 0;
    bool    _txOverflow = false;

    uint8_t _rxBuf[WIRE_BUFFER_SIZE];
    size_t  _rxLen = 0;
    size_t  _rxPos = 0;
};

extern TwoWire Wire;

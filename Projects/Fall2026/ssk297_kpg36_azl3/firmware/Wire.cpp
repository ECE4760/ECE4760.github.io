#include "Wire.h"
#include "hardware/gpio.h"
#include "pico/error.h"

TwoWire Wire(I2C_INSTANCE(WIRE_I2C_INDEX), WIRE_SDA_PIN, WIRE_SCL_PIN);

TwoWire::TwoWire(i2c_inst_t *inst, unsigned int sda_pin, unsigned int scl_pin)
    : _i2c(inst), _sda(sda_pin), _scl(scl_pin) {}

void TwoWire::setPins(unsigned int sda_pin, unsigned int scl_pin) {
    _sda = sda_pin;
    _scl = scl_pin;
}

void TwoWire::begin(void) {
    i2c_init(_i2c, _baud);
    gpio_set_function(_sda, GPIO_FUNC_I2C);
    gpio_set_function(_scl, GPIO_FUNC_I2C);
    // Qwiic boards carry their own pull-ups; the internal ones are a weak backup.
    gpio_pull_up(_sda);
    gpio_pull_up(_scl);
}

void TwoWire::end(void) {
    i2c_deinit(_i2c);
}

void TwoWire::setClock(uint32_t hz) {
    _baud = hz;
    i2c_set_baudrate(_i2c, hz);
}

void TwoWire::beginTransmission(uint8_t address) {
    _txAddr = address;
    _txLen = 0;
    _txOverflow = false;
}

size_t TwoWire::write(uint8_t data) {
    if (_txLen >= sizeof(_txBuf)) {
        _txOverflow = true;
        return 0;
    }
    _txBuf[_txLen++] = data;
    return 1;
}

size_t TwoWire::write(const uint8_t *data, size_t len) {
    size_t n = 0;
    while (n < len && write(data[n])) n++;
    return n;
}

uint8_t TwoWire::endTransmission(bool sendStop) {
    if (_txOverflow) return 1;

    int rc;
    if (_txLen == 0) {
        // Address-only probe (I2C scanners do this). The Pico SDK can't send a
        // zero-length write, so probe with a 1-byte read instead.
        uint8_t dummy;
        rc = i2c_read_timeout_us(_i2c, _txAddr, &dummy, 1, !sendStop, _timeout_us);
    } else {
        // sendStop == false  ->  nostop == true  ->  repeated START on next transfer
        rc = i2c_write_timeout_us(_i2c, _txAddr, _txBuf, _txLen, !sendStop, _timeout_us);
    }
    _txLen = 0;

    if (rc == PICO_ERROR_GENERIC) return 2;   // address NACK
    if (rc == PICO_ERROR_TIMEOUT) return 5;
    if (rc < 0) return 4;
    return 0;
}

uint8_t TwoWire::requestFrom(uint8_t address, size_t quantity, bool sendStop) {
    _rxLen = 0;
    _rxPos = 0;
    if (quantity == 0) return 0;
    if (quantity > sizeof(_rxBuf)) quantity = sizeof(_rxBuf);

    int rc = i2c_read_timeout_us(_i2c, address, _rxBuf, quantity, !sendStop, _timeout_us);
    if (rc < 0) return 0;

    _rxLen = (size_t)rc;
    return (uint8_t)_rxLen;
}

int TwoWire::available(void) {
    return (int)(_rxLen - _rxPos);
}

int TwoWire::read(void) {
    if (_rxPos >= _rxLen) return -1;
    return _rxBuf[_rxPos++];
}

int TwoWire::peek(void) {
    if (_rxPos >= _rxLen) return -1;
    return _rxBuf[_rxPos];
}

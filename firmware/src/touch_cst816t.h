// Minimal CST816T driver.

#pragma once

#include <Arduino.h>
#include <Wire.h>

#include "board_config.h"

class TouchCst816t {
 public:
  bool begin(TwoWire& bus) {
    _bus = &bus;

    pinMode(Board::PinTouchRst, OUTPUT);
    digitalWrite(Board::PinTouchRst, LOW);
    delay(20);
    digitalWrite(Board::PinTouchRst, HIGH);
    delay(60);

    pinMode(Board::PinTouchInt, INPUT_PULLUP);

    _bus->beginTransmission(Board::TouchAddress);
    if (_bus->endTransmission() != 0) {
      return false;
    }

    // 0xFA = interrupt control
    writeRegister(0xFA, 0x60);
    // 0xFE = auto-sleep disable
    writeRegister(0xFE, 0x01);
    _present = true;
    return true;
  }

  bool present() const { return _present; }

  bool read(uint16_t& x, uint16_t& y) {
    if (!_present) return false;

    uint8_t buf[6] = {0};
    _bus->beginTransmission(Board::TouchAddress);
    _bus->write(0x01);
    if (_bus->endTransmission(false) != 0) return false;
    if (_bus->requestFrom((uint8_t)Board::TouchAddress, (uint8_t)6) != 6) return false;
    for (uint8_t i = 0; i < 6; ++i) buf[i] = _bus->read();

    const uint8_t fingers = buf[1] & 0x0F;
    if (fingers == 0) return false;

    const uint16_t rawX = ((uint16_t)(buf[2] & 0x0F) << 8) | buf[3];
    const uint16_t rawY = ((uint16_t)(buf[4] & 0x0F) << 8) | buf[5];

    // Elecrow's driver discards (0,0) because controller says "invalid sample"
    if (rawX == 0 && rawY == 0) return false;
    if (rawX >= Board::ScreenWidth || rawY >= Board::ScreenHeight) return false;

    x = rawX;
    y = rawY;
    return true;
  }

 private:
  void writeRegister(uint8_t reg, uint8_t value) {
    _bus->beginTransmission(Board::TouchAddress);
    _bus->write(reg);
    _bus->write(value);
    _bus->endTransmission();
  }

  TwoWire* _bus = nullptr;
  bool _present = false;
};

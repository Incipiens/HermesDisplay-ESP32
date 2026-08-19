#pragma once

#include <Arduino.h>

#include "board_config.h"

namespace Encoder {

static const int8_t kTransitions[16] = {
     0, -1,  1,  0,
     1,  0,  0, -1,
    -1,  0,  0,  1,
     0,  1, -1,  0
};

static volatile uint8_t g_state     = 0;
static volatile int16_t g_subSteps  = 0;
static volatile int16_t g_detents   = 0;

static volatile uint32_t g_pressedAt = 0;
static volatile bool g_down = false;
static volatile uint16_t g_shortPress = 0;
static volatile uint16_t g_longPress  = 0;

constexpr uint32_t kDebounceMs = 40;
constexpr uint32_t kLongPressMs = 700;

void IRAM_ATTR onPhaseChange() {
  const uint8_t current = (uint8_t)((digitalRead(Board::PinEncoderA) << 1) | digitalRead(Board::PinEncoderB));
  const int8_t delta = kTransitions[(g_state << 2) | current];
  g_state = current;
  if (delta == 0) return;

  g_subSteps += delta;
  if (g_subSteps >= 4) {
    g_subSteps -= 4;
    g_detents++;
  } else if (g_subSteps <= -4) {
    g_subSteps += 4;
    g_detents--;
  }
}

void IRAM_ATTR onSwitchChange() {
  const uint32_t now = millis();
  const bool down = digitalRead(Board::PinEncoderSw) == LOW;

  if (down == g_down) return;
  if (now - g_pressedAt < kDebounceMs) return;

  g_down = down;
  if (down) {
    g_pressedAt = now;
  } else {
    const uint32_t held = now - g_pressedAt;
    g_pressedAt = now;
    if (held >= kLongPressMs) {
      g_longPress++;
    } else {
      g_shortPress++;
    }
  }
}

inline void begin() {
  pinMode(Board::PinEncoderA, INPUT_PULLUP);
  pinMode(Board::PinEncoderB, INPUT_PULLUP);
  pinMode(Board::PinEncoderSw, INPUT_PULLUP);

  g_state = (uint8_t)((digitalRead(Board::PinEncoderA) << 1) | digitalRead(Board::PinEncoderB));

  attachInterrupt(digitalPinToInterrupt(Board::PinEncoderA), onPhaseChange, CHANGE);
  attachInterrupt(digitalPinToInterrupt(Board::PinEncoderB), onPhaseChange, CHANGE);
  attachInterrupt(digitalPinToInterrupt(Board::PinEncoderSw), onSwitchChange, CHANGE);
}

inline int16_t takeDetents() {
  noInterrupts();
  const int16_t value = g_detents;
  g_detents = 0;
  interrupts();
  return value;
}

inline uint16_t takeShortPresses() {
  noInterrupts();
  const uint16_t value = g_shortPress;
  g_shortPress = 0;
  interrupts();
  return value;
}

inline uint16_t takeLongPresses() {
  noInterrupts();
  const uint16_t value = g_longPress;
  g_longPress = 0;
  interrupts();
  return value;
}
}

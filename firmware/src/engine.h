#pragma once
#include <Arduino.h>

// Engine status from the phone (coolant temperature PID 05, control module voltage PID 42).
struct EngineInfo {
  int16_t coolantC = 0;
  bool coolantValid = false;
  uint16_t decivolts = 0;  // battery volts x 10 (139 = 13.9 V)
  bool voltsValid = false;
};

// Warning shown as a banner over the other screens.
enum class EngineWarn : uint8_t { None, Overheat, LowVoltage };

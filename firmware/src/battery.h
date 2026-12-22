#pragma once
#include <Arduino.h>

// The gauge board's own battery, read from the AXP2101 power chip. Only meaningful if a
// 3.7 V lithium cell is fitted to the board's battery connector.
struct BatteryInfo {
  bool pmuOk = false;      // the power chip answered
  bool present = false;    // a battery is connected
  bool charging = false;
  bool full = false;       // charger reports charge done
  bool vbusIn = false;     // external power (USB / the bike's 5 V) is present
  uint8_t percent = 0;     // 0..100, from the chip's own fuel gauge
  uint16_t millivolts = 0; // battery voltage
};

namespace Battery {

// Call after Wire has been started (Clock::begin does that).
bool begin();

// Call every loop. Reads the chip at most every few seconds.
void poll(uint32_t nowMs);

const BatteryInfo &info();

}  // namespace Battery

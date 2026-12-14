#pragma once
#include <Arduino.h>

// Trip computer values, worked out on the phone (android/.../Trip.kt).
struct TripInfo {
  uint32_t centiMiles = 0;  // distance in hundredths of a mile
  uint16_t rideMin = 0;     // since the first movement of the trip
  uint16_t movingMin = 0;   // time actually moving
  uint8_t maxMph = 0;
  bool started = false;     // false until the bike first moves
};

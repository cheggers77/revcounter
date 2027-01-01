#pragma once
#include <Arduino.h>

// Turn-by-turn data from the phone (parsed from the Google Maps navigation notification).
// Maneuver codes must match android/.../Nav.kt.
enum NavManeuver : uint8_t {
  NAV_NONE = 0,  // no route / navigation ended
  NAV_STRAIGHT = 1,
  NAV_SLIGHT_LEFT = 2,
  NAV_LEFT = 3,
  NAV_SHARP_LEFT = 4,
  NAV_SLIGHT_RIGHT = 5,
  NAV_RIGHT = 6,
  NAV_SHARP_RIGHT = 7,
  NAV_KEEP_LEFT = 8,
  NAV_KEEP_RIGHT = 9,
  NAV_UTURN = 10,
  NAV_ROUNDABOUT = 11,  // exitNum = exit to take (0 = unknown)
  NAV_DESTINATION = 12,
  NAV_MERGE = 13,
  NAV_UNKNOWN = 15,  // route active but the instruction was not recognised
};

#define NAV_DIST_LEN 8
#define NAV_ROAD_LEN 24
#define NAV_TRIP_LEN 30

// Google Maps' own turn arrow is sent as an 8-bit mask (0 = background, 255 = arrow), at most
// this many pixels each way. Must match NavIcon.SIZE in android/.../NavIcon.kt.
#define NAV_ICON_MAX 144

struct NavInfo {
  uint8_t maneuver = NAV_NONE;
  uint8_t exitNum = 0;
  uint16_t metres = 0xFFFF;  // distance to the maneuver, 0xFFFF = unknown
  char dist[NAV_DIST_LEN + 1] = {0};  // as Maps shows it, e.g. "0.3 mi", "200 yd"
  char road[NAV_ROAD_LEN + 1] = {0};  // e.g. "A34", "High St"
  char trip[NAV_TRIP_LEN + 1] = {0};  // as Maps shows it, e.g. "18 min  8.2 mi  14:32 ETA"
};

#pragma once

// ---- Gauge tuning (check these against your bike's manual) ----
#define MAX_RPM      8000   // end of the scale
#define SHIFT_RPM    5000   // arc turns amber, ring turns amber
#define REDLINE_RPM  6000   // arc turns red, ring flashes red (engine limit is ~7000)

#define BRIGHTNESS   255    // 0..255, AMOLED brightness
#define FRAME_MS     33     // ~30 fps
#define DATA_TIMEOUT_MS 1500  // no RPM update for this long => "NO DATA"
#define ALERT_SHOW_MS   5000  // how long a WhatsApp sender pop-up stays on screen
#define ALERT_CALL_MS  20000  // max time a caller pop-up stays (cleared early when answered/ended)

// ---- Navigation ----
#define NAV_POPUP_M     400   // show the turn pop-up on other screens within this distance (~0.25 mi)
#define NAV_TIMEOUT_MS 10000  // no nav update for this long => treat the route as ended

// ---- Weather ----
#define WEATHER_MAX_AGE_MIN 120  // forecast older than this is not shown ("NO WEATHER")

// ---- BLE ----
#define BLE_DEVICE_NAME "RevCounter"
// Must match android/.../Uuids.kt
#define RPM_SERVICE_UUID "7d6c0001-5a3b-4f1e-9c2d-1b8e4a6f0001"
#define RPM_CHAR_UUID    "7d6c0002-5a3b-4f1e-9c2d-1b8e4a6f0001"

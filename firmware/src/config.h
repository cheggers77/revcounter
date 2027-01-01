#pragma once

// ---- Gauge tuning (check these against your bike's manual) ----
#define MAX_RPM      8000   // end of the scale
#define SHIFT_RPM    5000   // arc turns amber, ring turns amber
#define REDLINE_RPM  6000   // arc turns red, ring flashes red (rev limiter is 7000)

#define BRIGHTNESS   255    // 0..255, AMOLED brightness
#define FRAME_MS     20     // aim for ~50 fps (the serial monitor prints what the board really manages)

// ---- Needle smoothing (see glideRpm in main.cpp) ----
// Each new reading from the phone makes the needle glide to it, taking about one reading
// interval. A longer glide is smoother but lags more.
#define RPM_GLIDE_PCT       70   // glide time as a % of the gap between readings (lower = less lag, more stop-start)
#define RPM_INTERVAL_DEFAULT_MS 170  // assumed gap between readings until two have arrived
#define RPM_FILTER_MS       25   // light extra smoothing of the needle's corners (0 = none would be rough)
#define RPM_EXTRAP_MAX_MS  200   // when a reading is late, carry on at the last rate for at most this long
#define RPM_LEAD_MAX_RPM   300   // ...and never more than this many rpm, or more than the last step, past the newest reading
#define SPEED_FILTER_MS    100   // the same, for the speed
#define DATA_TIMEOUT_MS 1500  // no RPM update for this long => "NO DATA"
#define ALERT_SHOW_MS   5000  // how long a WhatsApp sender pop-up stays on screen
#define ALERT_CALL_MS  20000  // max time a caller pop-up stays (cleared early when answered/ended)

// ---- Touch (tap right half = next screen, left half = previous) ----
#define TOUCH_SWAP_XY       0    // set to 1 if left/right comes out as up/down
#define TOUCH_FLIP_X        0    // set to 1 if the right half goes backwards
#define TOUCH_FLIP_Y        0    // set to 1 if swiping up makes it dimmer
#define TOUCH_SWIPE_MIN    70    // pixels of vertical travel that count as a swipe
#define TOUCH_HSWIPE_MIN  100    // pixels of sideways travel that count as a left/right swipe
#define TOUCH_SWIPE_MAX_MS 1500  // slower than this is not a swipe
#define TOUCH_LONG_MS     1200   // press and hold this long (not moving) to switch dark / light
#define BRIGHT_POPUP_MS   1500   // how long the brightness bar stays on screen
#define TOUCH_TAP_MAX_MS  600    // longer than this is a hold, not a tap
#define TOUCH_TAP_SLOP     40    // pixels the finger may move and still be a tap
#define TOUCH_DEBOUNCE_MS 250    // ignore taps closer together than this

// ---- Music ----
#define MUSIC_TIMEOUT_MS 20000   // no music update for this long => treat as nothing playing
#define SKIP_FLASH_MS      900   // how long "NEXT" / "PREVIOUS" shows after a track-skip swipe

// ---- Engine status (coolant temperature and battery voltage) ----
#define ENGINE_WARM_C          70    // below this: "warming up"; reaching it: "warmed up"
#define ENGINE_HOT_C          110    // at or above: overheat warning
#define ENGINE_HOT_CLEAR_C    105    // warning clears once it falls below this
#define ENGINE_LOW_DECIVOLTS  125    // below 12.5 V with the engine running: low voltage warning
#define ENGINE_RUNNING_RPM    900    // "engine running" for the voltage check
#define ENGINE_LOWV_HOLD_MS  6000    // voltage must stay low this long (ignores the starter dip)
#define ENGINE_TIMEOUT_MS   15000    // no engine update for this long => values not shown
#define ENGINE_WARMED_MS     6000    // how long the "warmed up" pop-up stays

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
// The gauge sends one-byte commands to the phone (track skip) on this notify characteristic.
#define CMD_CHAR_UUID    "7d6c0003-5a3b-4f1e-9c2d-1b8e4a6f0001"

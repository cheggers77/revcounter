#pragma once
#include <Arduino.h>

enum class GaugeState : uint8_t {
  Waiting,  // no phone connected
  NoData,   // phone connected but RPM stale
  Live,
  Demo
};

// Cycled with the BOOT button.
enum class GaugeScreen : uint8_t {
  SpeedAndRevs,  // revs arc with speed in the middle
  RevsOnly,
  SpeedOnly,
  Count
};

bool gaugeBegin();
// speedMph < 0 means "no speed available" (shown as ---).
// clockText: "HH:MM" to show at the bottom of every screen, or nullptr for none.
// alertType/alertText: pop-up (ALERT_MESSAGE, ALERT_CALL, ALERT_WA_CALL) with a name,
// or alertText == nullptr for none.
void gaugeDraw(float rpm, float speedMph, GaugeScreen screen, GaugeState state, uint32_t nowMs,
               const char *clockText, char alertType, const char *alertText);

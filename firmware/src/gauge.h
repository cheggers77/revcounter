#pragma once
#include <Arduino.h>

#include "battery.h"
#include "engine.h"
#include "music.h"
#include "nav.h"
#include "trip.h"
#include "weather.h"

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
  Retro,         // classic analogue needle rev counter
  SpeedOnly,
  Trip,          // distance, ride time, max speed
  Engine,        // coolant temperature (warming up / warmed up) and battery voltage
  Battery,       // the gauge's own battery: charge, charging state, voltage
  Music,         // what the phone is playing
  Weather,       // forecast from the phone
  Nav,           // turn-by-turn from Google Maps
  Count
};

// Everything needed to draw one frame.
struct GaugeFrame {
  float rpm = 0;
  float speedMph = -1;  // < 0 = no speed (shown as ---)
  uint8_t gear = 0;     // 1..5, 0 = unknown (not shown)
  GaugeScreen screen = GaugeScreen::SpeedAndRevs;
  GaugeState state = GaugeState::Waiting;
  uint32_t nowMs = 0;
  const char *clockText = nullptr;  // "HH:MM", or nullptr for none
  char alertType = 0;               // ALERT_MESSAGE / ALERT_CALL / ALERT_WA_CALL
  const char *alertText = nullptr;  // name for the alert pop-up, or nullptr for none
  const NavInfo *nav = nullptr;     // active route, or nullptr for none
  const WeatherInfo *weather = nullptr;  // latest forecast, or nullptr if none / too old
  uint16_t weatherAgeMin = 0;       // how old that forecast is now
  const TripInfo *trip = nullptr;   // trip computer values, or nullptr if none received yet
  bool navPopup = false;            // show a turn pop-up over a non-Nav screen
  const EngineInfo *engine = nullptr;  // coolant / battery, or nullptr if none received recently
  EngineWarn engineWarn = EngineWarn::None;  // banner over every screen except Engine
  bool warmedUp = false;            // show the "engine warmed up" pop-up
  const BatteryInfo *battery = nullptr;  // the gauge's own battery, or nullptr if no data
  const MusicInfo *music = nullptr;      // what the phone is playing, or nullptr if nothing
  const uint16_t *musicArt = nullptr;    // album art, musicArtW x musicArtH RGB565, or nullptr
  uint8_t musicArtW = 0, musicArtH = 0;
  uint16_t musicDurSec = 0;              // track length in seconds, 0 = unknown (no progress bar)
  uint32_t musicPosMs = 0;               // position now, in milliseconds
  const char *musicFlash = nullptr;      // "NEXT >" / "< PREVIOUS" for a moment after a swipe
  const uint8_t *navIcon = nullptr;      // Google Maps' turn arrow, 8-bit mask, or nullptr
  uint8_t navIconW = 0, navIconH = 0;
  uint32_t navIconSeq = 0;               // changes with each new arrow
  uint8_t brightLevel = 0;          // 1..brightLevels while the brightness bar is shown, else 0
  uint8_t brightLevels = 0;
};

bool gaugeBegin();
void gaugeDraw(const GaugeFrame &f);
void gaugeSetBrightness(uint8_t value);  // 0..255, AMOLED brightness
void gaugeSetLightMode(bool light);      // false = dark theme (default), true = light theme
uint32_t gaugeLastFlushMs();             // time the last frame spent being sent to the panel

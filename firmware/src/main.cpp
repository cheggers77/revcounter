#include <Arduino.h>
#include <Preferences.h>

#include "clock.h"
#include "config.h"
#include "gauge.h"
#include "pin_config.h"
#include "nav.h"
#include "rpm_link.h"
#include "touch.h"

static bool demoMode = false;
static GaugeScreen screen = GaugeScreen::SpeedAndRevs;
static uint32_t lastFrame = 0;
static float shownRpm = 0;    // smoothed values actually drawn
static float shownMph = 0;

// BOOT button: short press = next screen, long press (>= 1 s) = toggle demo mode.
// Brightness: swipe up / down on the touch screen steps through these levels. The chosen
// level is saved so it survives a power cycle. The top level is full brightness.
static const uint8_t BRIGHT_LEVELS[] = {20, 55, 100, 170, 255};
static const uint8_t BRIGHT_COUNT = sizeof(BRIGHT_LEVELS) / sizeof(BRIGHT_LEVELS[0]);
static uint8_t brightIdx = BRIGHT_COUNT - 1;
static uint32_t brightPopupUntil = 0;

// Dark / light mode: press and hold on the touch screen to switch. Saved across power cycles.
static bool lightMode = false;

static void toggleTheme() {
  lightMode = !lightMode;
  gaugeSetLightMode(lightMode);
  Preferences p;
  if (p.begin("gauge", false)) {
    p.putBool("light", lightMode);
    p.end();
  }
}

static void applyBrightness(bool save) {
  gaugeSetBrightness(BRIGHT_LEVELS[brightIdx]);
  if (save) {
    Preferences p;
    if (p.begin("gauge", false)) {
      p.putUChar("bright", brightIdx);
      p.end();
    }
  }
}

static bool btnDown = false;
static uint32_t btnSince = 0;
static bool longHandled = false;

static void handleButton(uint32_t now) {
  bool pressed = digitalRead(BOOT_BUTTON) == LOW;
  if (pressed && !btnDown) {
    btnDown = true;
    btnSince = now;
    longHandled = false;
  } else if (pressed && btnDown && !longHandled && now - btnSince >= 1000) {
    longHandled = true;
    demoMode = !demoMode;
  } else if (!pressed && btnDown) {
    btnDown = false;
    if (!longHandled && now - btnSince > 30) {
      screen = (GaugeScreen)(((uint8_t)screen + 1) % (uint8_t)GaugeScreen::Count);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  if (!gaugeBegin()) {
    Serial.println("Display init failed");
  }
  {
    Preferences p;
    if (p.begin("gauge", true)) {
      const uint8_t saved = p.getUChar("bright", BRIGHT_COUNT - 1);
      if (saved < BRIGHT_COUNT) brightIdx = saved;
      lightMode = p.getBool("light", false);
      p.end();
    }
    applyBrightness(false);
    gaugeSetLightMode(lightMode);
  }
  Clock::begin();  // also starts the I2C bus that touch uses
  Touch::begin();
  Battery::begin();
  RpmLink::begin();
  Serial.println("Rev counter ready. BOOT: short = next screen, long = demo mode. "
                 "Touch: tap right/left half = next/previous, swipe up/down = brightness, "
                 "hold = dark/light mode.");
}

void loop() {
  uint32_t now = millis();
  handleButton(now);

  Battery::poll(now);
  const uint8_t screenCount = (uint8_t)GaugeScreen::Count;
  switch (Touch::poll(now)) {
    case Touch::Event::Next:
      screen = (GaugeScreen)(((uint8_t)screen + 1) % screenCount);
      break;
    case Touch::Event::Prev:
      screen = (GaugeScreen)(((uint8_t)screen + screenCount - 1) % screenCount);
      break;
    case Touch::Event::BrightUp:
      if (brightIdx < BRIGHT_COUNT - 1) brightIdx++;
      applyBrightness(true);
      brightPopupUntil = now + BRIGHT_POPUP_MS;
      break;
    case Touch::Event::BrightDown:
      if (brightIdx > 0) brightIdx--;
      applyBrightness(true);
      brightPopupUntil = now + BRIGHT_POPUP_MS;
      break;
    case Touch::Event::ToggleTheme:
      toggleTheme();
      break;
    default:
      break;
  }

  if (now - lastFrame < FRAME_MS) {
    delay(1);
    return;
  }
  lastFrame = now;

  GaugeState state;
  float targetRpm = 0;
  float targetMph = -1;  // < 0 = no speed

  if (demoMode) {
    state = GaugeState::Demo;
    // Slow sweep between ~200 and ~7800 rpm, with a speed that follows the revs.
    targetRpm = 4000.0f + 3800.0f * sinf(now / 2500.0f - 1.5708f);
    targetMph = targetRpm / MAX_RPM * 75.0f;
  } else if (!RpmLink::clientConnected()) {
    state = GaugeState::Waiting;
  } else {
    uint32_t last = RpmLink::lastUpdateMs();
    if (last == 0 || now - last > DATA_TIMEOUT_MS) {
      state = GaugeState::NoData;
    } else {
      state = GaugeState::Live;
      targetRpm = RpmLink::rpm();
      int kmh = RpmLink::speedKmh();
      if (kmh >= 0) targetMph = kmh * 0.621371f;
    }
  }

  // Light smoothing so the display doesn't jitter between 10 Hz updates.
  shownRpm += (targetRpm - shownRpm) * 0.35f;
  if (targetMph < 0) {
    shownMph = -1;
  } else {
    if (shownMph < 0) shownMph = targetMph;
    shownMph += (targetMph - shownMph) * 0.35f;
  }
  // Time from the phone (sent even when the bike adapter is not connected).
  uint32_t epoch, rxMs;
  if (RpmLink::takeTime(epoch, rxMs)) Clock::sync(epoch, rxMs);
  char clockBuf[8];
  const char *clockText = Clock::format(clockBuf, sizeof(clockBuf)) ? clockBuf : nullptr;

  // Alerts: a WhatsApp message shows for ALERT_SHOW_MS; a call shows until the phone
  // clears it (answered / ended) or ALERT_CALL_MS passes, whichever is first.
  static char alertBuf[ALERT_MAX_LEN + 1];
  static char alertType = 0;
  static uint32_t alertUntil = 0;
  char newType;
  char newText[ALERT_MAX_LEN + 1];
  if (RpmLink::takeAlert(newType, newText, sizeof(newText))) {
    if (newType == ALERT_CLEAR) {
      // Only a call is cleared early; a message pop-up runs its 5 s.
      if (alertType == ALERT_CALL || alertType == ALERT_WA_CALL) alertUntil = now;
    } else {
      memcpy(alertBuf, newText, sizeof(alertBuf));
      alertType = newType;
      const bool isCall = newType == ALERT_CALL || newType == ALERT_WA_CALL;
      alertUntil = now + (isCall ? ALERT_CALL_MS : ALERT_SHOW_MS);
    }
  }
  const char *alertText = ((int32_t)(alertUntil - now) > 0) ? alertBuf : nullptr;

  // Navigation: the phone re-sends the current instruction every couple of seconds, so a
  // route that goes quiet (Maps closed, phone disconnected) expires after NAV_TIMEOUT_MS.
  static NavInfo nav;
  static uint32_t navRxMs = 0;
  if (RpmLink::takeNav(nav)) navRxMs = now;
  const bool navActive = nav.maneuver != NAV_NONE && navRxMs != 0 && now - navRxMs < NAV_TIMEOUT_MS;

  // Weather: the phone re-sends it every minute. Keep showing the last forecast if the phone
  // goes away, with its age, but drop it after WEATHER_MAX_AGE_MIN.
  static WeatherInfo weather;
  static uint32_t weatherRxMs = 0;
  if (RpmLink::takeWeather(weather)) weatherRxMs = now;
  const uint32_t weatherAge = weather.ageMin + (now - weatherRxMs) / 60000;
  const bool weatherOk = weather.valid && weatherRxMs != 0 && weatherAge <= WEATHER_MAX_AGE_MIN;

  // Trip: the phone keeps the real values; show the last ones received.
  static TripInfo trip;
  static bool haveTrip = false;
  if (RpmLink::takeTrip(trip)) haveTrip = true;

  // Engine status: coolant and battery from the phone. Values older than ENGINE_TIMEOUT_MS
  // are dropped. Demo mode fakes a warm-up (25 -> 95 C over 70 s, then repeats).
  static EngineInfo engine;
  static uint32_t engineRxMs = 0;
  if (RpmLink::takeEngine(engine)) engineRxMs = now;
  EngineInfo demoEngine;
  const EngineInfo *eng = nullptr;
  if (state == GaugeState::Demo) {
    demoEngine.coolantValid = true;
    const int demoSec = (int)((now / 1000) % 100);
    demoEngine.coolantC = 25 + (demoSec < 70 ? demoSec : 70);
    demoEngine.voltsValid = true;
    demoEngine.decivolts = 139;
    eng = &demoEngine;
  } else if (engineRxMs != 0 && now - engineRxMs < ENGINE_TIMEOUT_MS) {
    eng = &engine;
  }

  static bool engHot = false, engSeenCold = false;
  static uint32_t lowVSince = 0, warmedUntil = 0;
  EngineWarn engWarn = EngineWarn::None;
  if (eng != nullptr && eng->coolantValid) {
    if (eng->coolantC >= ENGINE_HOT_C) engHot = true;
    else if (eng->coolantC < ENGINE_HOT_CLEAR_C) engHot = false;
    if (eng->coolantC < ENGINE_WARM_C) {
      engSeenCold = true;
    } else if (engSeenCold) {
      // Crossed the warm-up temperature while we were watching: announce it once. (A bike
      // that is already warm when the app connects does not trigger it.)
      engSeenCold = false;
      warmedUntil = now + ENGINE_WARMED_MS;
    }
  } else {
    engHot = false;
  }
  // Low voltage only counts with the engine running, and must last a few seconds so the
  // dip while starting does not trigger it.
  const bool running = (state == GaugeState::Live || state == GaugeState::Demo) &&
                       shownRpm >= ENGINE_RUNNING_RPM;
  if (eng != nullptr && eng->voltsValid && running && eng->decivolts < ENGINE_LOW_DECIVOLTS) {
    if (lowVSince == 0) lowVSince = now;
  } else {
    lowVSince = 0;
  }
  if (engHot) engWarn = EngineWarn::Overheat;
  else if (lowVSince != 0 && now - lowVSince >= ENGINE_LOWV_HOLD_MS) engWarn = EngineWarn::LowVoltage;

  // Demo mode fakes a battery that drains and charges, so the screen can be seen on the
  // bench even with no cell fitted.
  BatteryInfo demoBattery;
  if (state == GaugeState::Demo) {
    const uint32_t t = (now / 400) % 200;  // 0..199
    demoBattery.pmuOk = true;
    demoBattery.present = true;
    demoBattery.charging = t >= 100;
    demoBattery.percent = t < 100 ? 100 - t : t - 100;
    demoBattery.millivolts = 3300 + demoBattery.percent * 9;
  }

  // Music: the phone re-sends the current track every 5 s while something is playing, so a
  // track that goes quiet (phone gone, app closed) expires after MUSIC_TIMEOUT_MS.
  static MusicInfo music;
  static uint32_t musicRxMs = 0;
  if (RpmLink::takeMusic(music)) musicRxMs = now;
  MusicInfo demoMusic;
  const MusicInfo *musicPtr = nullptr;
  if (state == GaugeState::Demo) {
    snprintf(demoMusic.title, sizeof(demoMusic.title), "Demo track with a long title");
    snprintf(demoMusic.artist, sizeof(demoMusic.artist), "Demo Artist");
    demoMusic.valid = true;
    demoMusic.playing = ((now / 4000) % 4) != 3;  // pauses now and then
    musicPtr = &demoMusic;
  } else if (music.valid && musicRxMs != 0 && now - musicRxMs < MUSIC_TIMEOUT_MS) {
    musicPtr = &music;
  }

  GaugeFrame f;
  f.music = musicPtr;
  f.battery = (state == GaugeState::Demo) ? &demoBattery : &Battery::info();
  if ((int32_t)(brightPopupUntil - now) > 0) {
    f.brightLevel = brightIdx + 1;
    f.brightLevels = BRIGHT_COUNT;
  }
  f.engine = eng;
  f.engineWarn = engWarn;
  f.warmedUp = (int32_t)(warmedUntil - now) > 0;
  f.trip = haveTrip ? &trip : nullptr;
  f.weather = weatherOk ? &weather : nullptr;
  f.weatherAgeMin = weatherOk ? weatherAge : 0;
  f.rpm = shownRpm;
  f.speedMph = shownMph;
  if (state == GaugeState::Demo) {
    f.gear = 1 + (now / 3000) % 5;  // cycle 1..5 so the indicator can be seen on the bench
  } else if (state == GaugeState::Live) {
    f.gear = RpmLink::gear();
  }
  f.screen = screen;
  f.state = state;
  f.nowMs = now;
  f.clockText = clockText;
  f.alertType = alertType;
  f.alertText = alertText;
  f.nav = navActive ? &nav : nullptr;
  // Pop up on the other screens when the next turn is close.
  f.navPopup = navActive && nav.metres != 0xFFFF && nav.metres <= NAV_POPUP_M;
  gaugeDraw(f);
}

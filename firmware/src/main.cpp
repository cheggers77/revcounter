#include <Arduino.h>

#include "clock.h"
#include "config.h"
#include "gauge.h"
#include "pin_config.h"
#include "nav.h"
#include "rpm_link.h"

static bool demoMode = false;
static GaugeScreen screen = GaugeScreen::SpeedAndRevs;
static uint32_t lastFrame = 0;
static float shownRpm = 0;    // smoothed values actually drawn
static float shownMph = 0;

// BOOT button: short press = next screen, long press (>= 1 s) = toggle demo mode.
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
  Clock::begin();
  RpmLink::begin();
  Serial.println("Rev counter ready. BOOT: short = next screen, long = demo mode.");
}

void loop() {
  uint32_t now = millis();
  handleButton(now);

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

  GaugeFrame f;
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

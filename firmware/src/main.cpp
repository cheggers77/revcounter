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

// Track skipping: a sideways swipe on the music screen asks the phone to go to the previous
// (swipe left) or next (swipe right) track, and the screen says so for a moment. Only on the
// music screen, so a swipe anywhere else cannot skip a song.
static const char *skipFlashText = nullptr;
static uint32_t skipFlashUntil = 0;

static void skipTrack(bool next, uint32_t now) {
  if (screen != GaugeScreen::Music) return;
  if (!RpmLink::sendCommand(next ? CMD_NEXT_TRACK : CMD_PREV_TRACK)) return;  // no phone
  skipFlashText = next ? "NEXT >" : "< PREVIOUS";
  skipFlashUntil = now + SKIP_FLASH_MS;
  Serial.printf("Music: %s track requested\n", next ? "next" : "previous");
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

// ---- RPM smoothing ---------------------------------------------------------------------
// The phone sends a new reading about 6 times a second, at uneven gaps. Each time one
// arrives, the needle glides from where it is now to the new reading, taking about one
// reading interval (measured from the last gaps) to get there. The needle is never
// snapped to a reading, so it moves continuously. If the next reading is late, the needle
// carries on a little at the last rate of change, within the limits in config.h.
static uint32_t rpmSampleMs = 0;  // when the newest reading arrived (0 = none yet)
static float rpmFrom = 0;         // where the needle was when that reading arrived
static float rpmTo = 0;           // the newest reading
static float rpmSlope = 0;        // revs per millisecond between the last two readings
static float rpmStep = 0;         // change between the last two readings
static float rpmIntervalMs = RPM_INTERVAL_DEFAULT_MS;  // smoothed gap between readings
static uint32_t rpmReads = 0, rpmMaxGapMs = 0;         // for the serial report

static float glideRpm(uint32_t now, uint32_t sampleMs, float rpm, float shown) {
  if (sampleMs != rpmSampleMs) {
    if (rpmSampleMs != 0) {
      const uint32_t dt = sampleMs - rpmSampleMs;
      rpmReads++;
      if (dt > rpmMaxGapMs) rpmMaxGapMs = dt;
      if (dt >= 20 && dt <= 600) {
        rpmIntervalMs += 0.25f * ((float)dt - rpmIntervalMs);
        float slope = (rpm - rpmTo) / (float)dt;
        if (slope > 12.0f) slope = 12.0f;  // 12 rpm/ms is faster than the engine can rev
        if (slope < -12.0f) slope = -12.0f;
        rpmSlope = slope;
        rpmStep = rpm - rpmTo;
      } else {
        rpmSlope = 0;
        rpmStep = 0;
      }
      rpmFrom = shown;
    } else {
      rpmFrom = rpm;
      rpmSlope = 0;
    }
    rpmTo = rpm;
    rpmSampleMs = sampleMs;
  }
  float since = (float)(int32_t)(now - rpmSampleMs);
  if (since < 0) since = 0;  // the reading arrived a moment after this frame started
  const float glide = rpmIntervalMs * (RPM_GLIDE_PCT / 100.0f);
  float r;
  if (since < glide) {
    r = rpmFrom + (rpmTo - rpmFrom) * (since / glide);
  } else {
    // Late reading: carry on at the last rate, but never far. Without the limits the needle
    // would overshoot (past the shift light or redline) when a hard pull ends.
    float extra = since - glide;
    if (extra > RPM_EXTRAP_MAX_MS) extra = RPM_EXTRAP_MAX_MS;
    float lead = rpmSlope * extra;
    // The limit follows the size of the last step, so a fast drop or pull is not cut short.
    const float cap = fminf(fabsf(rpmStep), (float)RPM_LEAD_MAX_RPM);
    if (lead > cap) lead = cap;
    if (lead < -cap) lead = -cap;
    r = rpmTo + lead;
  }
  if (r < 0) r = 0;
  if (r > MAX_RPM) r = MAX_RPM;
  return r;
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
    case Touch::Event::SwipeLeft:  // back to the previous track
      skipTrack(false, now);
      break;
    case Touch::Event::SwipeRight:  // forward to the next track
      skipTrack(true, now);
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
      targetRpm = glideRpm(now, last, (float)RpmLink::rpm(), shownRpm);
      int kmh = RpmLink::speedKmh();
      if (kmh >= 0) targetMph = kmh * 0.621371f;
    }
  }

  if (state != GaugeState::Live) {
    rpmSampleMs = 0;  // forget the slope, so the next reading starts clean
    rpmSlope = 0;
  }

  // Ease the shown values towards the targets. The filter depends on the time since the last
  // frame, not on the frame rate, so the needle moves the same at 20 or 40 fps.
  static uint32_t lastFilterMs = 0;
  float dtMs = lastFilterMs ? (float)(now - lastFilterMs) : (float)FRAME_MS;
  lastFilterMs = now;
  if (dtMs > 200.0f) dtMs = 200.0f;
  shownRpm += (targetRpm - shownRpm) * (1.0f - expf(-dtMs / RPM_FILTER_MS));
  if (targetMph < 0) {
    shownMph = -1;
  } else {
    if (shownMph < 0) shownMph = targetMph;
    shownMph += (targetMph - shownMph) * (1.0f - expf(-dtMs / SPEED_FILTER_MS));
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
  // Track length and position arrive in their own message. The phone gives the position at
  // the moment it sent it; the gauge counts on from there while playing.
  static MusicTime musicTime;
  static uint32_t musicTimeRxMs = 0;
  if (RpmLink::takeMusicTime(musicTime)) musicTimeRxMs = now;
  MusicInfo demoMusic;
  const MusicInfo *musicPtr = nullptr;
  uint16_t musicDurSec = 0;
  uint32_t musicPosMs = 0;
  if (state == GaugeState::Demo) {
    snprintf(demoMusic.title, sizeof(demoMusic.title), "Demo track with a long title");
    snprintf(demoMusic.artist, sizeof(demoMusic.artist), "Demo Artist");
    demoMusic.valid = true;
    demoMusic.playing = ((now / 4000) % 4) != 3;  // pauses now and then
    musicPtr = &demoMusic;
    musicDurSec = 215;
    musicPosMs = now % (215UL * 1000UL);
  } else if (music.valid && musicRxMs != 0 && now - musicRxMs < MUSIC_TIMEOUT_MS) {
    musicPtr = &music;
    if (musicTime.valid && musicTimeRxMs != 0) {
      uint32_t pos = (uint32_t)musicTime.posSec * 1000UL;
      if (musicTime.playing) pos += now - musicTimeRxMs;
      const uint32_t end = (uint32_t)musicTime.durationSec * 1000UL;
      musicDurSec = musicTime.durationSec;
      musicPosMs = pos > end ? end : pos;
    }
  }

  GaugeFrame f;
  f.music = musicPtr;
  f.musicDurSec = musicDurSec;
  f.musicPosMs = musicPosMs;
  if (skipFlashText != nullptr && (int32_t)(skipFlashUntil - now) > 0) f.musicFlash = skipFlashText;
  if (musicPtr != nullptr && state != GaugeState::Demo) {
    f.musicArt = RpmLink::musicArt(f.musicArtW, f.musicArtH);
  }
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
  if (navActive) f.navIcon = RpmLink::navIcon(f.navIconW, f.navIconH, f.navIconSeq);
  // Pop up on the other screens when the next turn is close.
  f.navPopup = navActive && nav.metres != 0xFFFF && nav.metres <= NAV_POPUP_M;
  const uint32_t drawStart = millis();
  gaugeDraw(f);

  // Frame rate report on the serial monitor, every 5 s.
  static uint32_t statFrames = 0, statDrawMs = 0, statSince = 0;
  statFrames++;
  statDrawMs += millis() - drawStart;
  if (statSince == 0) statSince = now;
  if (now - statSince >= 5000) {
    Serial.printf("RPM readings: %u/s, longest gap %u ms\n",
                  (unsigned)(rpmReads * 1000UL / (now - statSince)), (unsigned)rpmMaxGapMs);
    rpmReads = 0;
    rpmMaxGapMs = 0;
    Serial.printf("Display: %u fps, draw %u ms per frame (last send to panel %u ms)\n",
                  (unsigned)(statFrames * 1000UL / (now - statSince)),
                  (unsigned)(statDrawMs / statFrames), (unsigned)gaugeLastFlushMs());
    statSince = now;
    statFrames = 0;
    statDrawMs = 0;
  }
}

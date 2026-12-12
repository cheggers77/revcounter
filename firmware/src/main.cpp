#include <Arduino.h>

#include "config.h"
#include "gauge.h"
#include "pin_config.h"
#include "rpm_link.h"

static bool demoMode = false;
static uint32_t lastFrame = 0;
static uint32_t lastButton = 0;
static float shown = 0;  // smoothed RPM actually drawn

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  if (!gaugeBegin()) {
    Serial.println("Display init failed");
  }
  RpmLink::begin();
  Serial.println("Rev counter ready. Press BOOT to toggle demo mode.");
}

void loop() {
  uint32_t now = millis();

  // BOOT button toggles the demo sweep (bench testing without the bike).
  if (digitalRead(BOOT_BUTTON) == LOW && now - lastButton > 300) {
    lastButton = now;
    demoMode = !demoMode;
  }

  if (now - lastFrame < FRAME_MS) {
    delay(1);
    return;
  }
  lastFrame = now;

  GaugeState state;
  float target = 0;

  if (demoMode) {
    state = GaugeState::Demo;
    // Slow sweep between ~200 and ~7800 rpm.
    target = 4000.0f + 3800.0f * sinf(now / 2500.0f - 1.5708f);
  } else if (!RpmLink::clientConnected()) {
    state = GaugeState::Waiting;
  } else {
    uint32_t last = RpmLink::lastUpdateMs();
    if (last == 0 || now - last > DATA_TIMEOUT_MS) {
      state = GaugeState::NoData;
    } else {
      state = GaugeState::Live;
      target = RpmLink::rpm();
    }
  }

  // Light smoothing so the arc doesn't jitter between 10 Hz updates.
  shown += (target - shown) * 0.35f;
  gaugeDraw(shown, state, now);
}

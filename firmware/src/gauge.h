#pragma once
#include <Arduino.h>

enum class GaugeState : uint8_t {
  Waiting,  // no phone connected
  NoData,   // phone connected but RPM stale
  Live,
  Demo
};

bool gaugeBegin();
void gaugeDraw(float rpm, GaugeState state, uint32_t nowMs);

#include "battery.h"

#include <Wire.h>

#define XPOWERS_CHIP_AXP2101
#include <XPowersLib.h>

#include "pin_config.h"

namespace {

constexpr uint32_t POLL_MS = 3000;

XPowersPMU g_pmu;
BatteryInfo g_info;
uint32_t g_lastPoll = 0;
bool g_polled = false;

}  // namespace

namespace Battery {

bool begin() {
  // Same call pattern as Waveshare's own AXP2101 example for this board.
  if (!g_pmu.begin(Wire, AXP2101_SLAVE_ADDRESS, IIC_SDA, IIC_SCL)) {
    Serial.println("Battery: AXP2101 did not answer, no battery screen data");
    return false;
  }
  // Only switch on the measurements. The charger settings are left as the board has them.
  g_pmu.enableBattDetection();
  g_pmu.enableBattVoltageMeasure();
  g_pmu.enableVbusVoltageMeasure();
  g_info.pmuOk = true;
  Serial.println("Battery: AXP2101 ready");
  return true;
}

void poll(uint32_t now) {
  if (!g_info.pmuOk) return;
  if (g_polled && now - g_lastPoll < POLL_MS) return;
  g_polled = true;
  g_lastPoll = now;

  BatteryInfo b;
  b.pmuOk = true;
  b.present = g_pmu.isBatteryConnect();
  b.vbusIn = g_pmu.isVbusIn();
  if (b.present) {
    b.charging = g_pmu.isCharging();
    b.full = g_pmu.getChargerStatus() == XPOWERS_AXP2101_CHG_DONE_STATE;
    const int pct = g_pmu.getBatteryPercent();
    b.percent = pct < 0 ? 0 : pct > 100 ? 100 : (uint8_t)pct;
    b.millivolts = g_pmu.getBattVoltage();
  }
  g_info = b;
}

const BatteryInfo &info() { return g_info; }

}  // namespace Battery

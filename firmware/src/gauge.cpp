#include "gauge.h"

#include <Arduino_GFX_Library.h>
#include <math.h>

#include "config.h"
#include "pin_config.h"
#include "rpm_link.h"  // ALERT_* types

namespace {

Arduino_DataBus *bus = new Arduino_ESP32QSPI(
    LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 *panel = new Arduino_CO5300(
    bus, LCD_RESET, 0 /* rotation */, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
// Full-frame buffer in PSRAM; drawn off-screen then pushed in one go (no flicker).
Arduino_Canvas *cv = new Arduino_Canvas(LCD_WIDTH, LCD_HEIGHT, panel);

constexpr int CX = LCD_WIDTH / 2;
constexpr int CY = LCD_HEIGHT / 2;
constexpr float START_DEG = 135.0f;  // bottom-left; angles grow clockwise on screen
constexpr float SWEEP_DEG = 270.0f;
constexpr int SEGMENTS = 80;
constexpr float R_OUT = 215.0f;
constexpr float R_IN = 175.0f;

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
constexpr uint16_t C_BLACK = 0x0000;
constexpr uint16_t C_OFF = rgb(28, 28, 32);
constexpr uint16_t C_NORMAL = rgb(240, 240, 240);
constexpr uint16_t C_SHIFT = rgb(255, 170, 0);
constexpr uint16_t C_RED = rgb(255, 40, 30);
constexpr uint16_t C_IDLE = rgb(110, 110, 120);
constexpr uint16_t C_TICK = rgb(150, 150, 160);
constexpr uint16_t C_ALERT = rgb(37, 211, 102);  // WhatsApp green
constexpr uint16_t C_CALL = rgb(0, 160, 255);    // phone call blue

const char *alertTitle(char type) {
  switch (type) {
    case ALERT_CALL: return "INCOMING CALL";
    case ALERT_WA_CALL: return "WHATSAPP CALL";
    default: return "WHATSAPP";
  }
}

void polar(float deg, float r, int16_t &x, int16_t &y) {
  float a = deg * DEG_TO_RAD;
  x = CX + (int16_t)lroundf(cosf(a) * r);
  y = CY + (int16_t)lroundf(sinf(a) * r);
}

void quad(float d0, float d1, float rin, float rout, uint16_t col) {
  int16_t x0, y0, x1, y1, x2, y2, x3, y3;
  polar(d0, rout, x0, y0);
  polar(d1, rout, x1, y1);
  polar(d1, rin, x2, y2);
  polar(d0, rin, x3, y3);
  cv->fillTriangle(x0, y0, x1, y1, x2, y2, col);
  cv->fillTriangle(x0, y0, x2, y2, x3, y3, col);
}

void centerText(const char *s, int cx, int cy, uint8_t size, uint16_t col) {
  int16_t x1, y1;
  uint16_t w, h;
  cv->setTextSize(size);
  cv->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  cv->setCursor(cx - (int)w / 2 - x1, cy - (int)h / 2 - y1);
  cv->setTextColor(col);
  cv->print(s);
}

uint16_t colorForRpm(float rpm, bool live) {
  if (!live) return C_IDLE;
  if (rpm >= REDLINE_RPM) return C_RED;
  if (rpm >= SHIFT_RPM) return C_SHIFT;
  return C_NORMAL;
}

// Shift ring around the edge: steady amber above SHIFT, flashing red above REDLINE.
void drawShiftRing(float rpm, bool live, uint32_t nowMs) {
  if (!live || rpm < SHIFT_RPM) return;
  bool show = true;
  uint16_t col = C_SHIFT;
  if (rpm >= REDLINE_RPM) {
    col = C_RED;
    show = ((nowMs / 100) % 2) == 0;
  }
  if (show) {
    cv->fillCircle(CX, CY, CX - 1, col);
    cv->fillCircle(CX, CY, CX - 9, C_BLACK);
  }
}

// Segmented arc plus ticks and 0..8 labels.
void drawArc(float rpm, bool live, bool withLabels) {
  const float segDeg = SWEEP_DEG / SEGMENTS;
  for (int i = 0; i < SEGMENTS; i++) {
    float segStartRpm = (float)i / SEGMENTS * MAX_RPM;
    float segMidRpm = ((float)i + 0.5f) / SEGMENTS * MAX_RPM;
    bool lit = live && (segStartRpm < rpm);
    uint16_t col = lit ? colorForRpm(segMidRpm, true) : C_OFF;
    float d0 = START_DEG + i * segDeg + 0.4f;
    float d1 = START_DEG + (i + 1) * segDeg - 0.4f;
    quad(d0, d1, R_IN, R_OUT, col);
  }
  if (!withLabels) return;
  for (int k = 0; k * 1000 <= MAX_RPM; k++) {
    float deg = START_DEG + SWEEP_DEG * ((float)k * 1000 / MAX_RPM);
    int16_t xa, ya, xb, yb, xl, yl;
    polar(deg, R_IN - 4, xa, ya);
    polar(deg, R_IN - 16, xb, yb);
    uint16_t tc = ((k * 1000) >= REDLINE_RPM) ? C_RED : C_TICK;
    cv->drawLine(xa, ya, xb, yb, tc);
    cv->drawLine(xa + 1, ya, xb + 1, yb, tc);
    polar(deg, R_IN - 36, xl, yl);
    char lbl[4];
    snprintf(lbl, sizeof(lbl), "%d", k);
    centerText(lbl, xl, yl, 3, tc);
  }
}

void speedText(char *buf, size_t n, float speedMph, bool live) {
  if (live && speedMph >= 0) {
    snprintf(buf, n, "%d", (int)(speedMph + 0.5f));
  } else {
    snprintf(buf, n, "---");
  }
}

void drawStatus(GaugeState state, int y) {
  switch (state) {
    case GaugeState::Waiting:
      centerText("WAITING FOR PHONE", CX, y, 2, C_IDLE);
      break;
    case GaugeState::NoData:
      centerText("NO DATA", CX, y, 2, C_SHIFT);
      break;
    case GaugeState::Demo:
      centerText("DEMO", CX, y, 2, C_SHIFT);
      break;
    default:
      break;
  }
}

}  // namespace

bool gaugeBegin() {
  if (!panel->begin()) return false;
  if (!cv->begin(GFX_SKIP_OUTPUT_BEGIN)) return false;  // panel already started
  panel->setBrightness(BRIGHTNESS);
  cv->fillScreen(C_BLACK);
  cv->flush();
  return true;
}

void gaugeDraw(float rpm, float speedMph, GaugeScreen screen, GaugeState state, uint32_t nowMs,
               const char *clockText, char alertType, const char *alertText) {
  const uint16_t alertCol = (alertType == ALERT_CALL) ? C_CALL : C_ALERT;
  const bool live = (state == GaugeState::Live || state == GaugeState::Demo);
  if (!live) rpm = 0;
  if (rpm < 0) rpm = 0;
  if (rpm > MAX_RPM) rpm = MAX_RPM;

  cv->fillScreen(C_BLACK);
  // Edge rings are drawn first (as a filled disc then a black inner disc), so all
  // other content goes on top. The shift ring takes priority over the alert ring.
  if (live && rpm >= SHIFT_RPM) {
    drawShiftRing(rpm, live, nowMs);
  } else if (alertText != nullptr) {
    // Calls blink (2 Hz) to stand out from a message; messages are steady.
    const bool isCall = alertType == ALERT_CALL || alertType == ALERT_WA_CALL;
    if (!isCall || ((nowMs / 250) % 2) == 0) {
      cv->fillCircle(CX, CY, CX - 1, alertCol);
      cv->fillCircle(CX, CY, CX - 9, C_BLACK);
    }
  }

  char num[8];
  int shownRpm = ((int)(rpm + 5) / 10) * 10;

  switch (screen) {
    case GaugeScreen::SpeedAndRevs: {
      drawArc(rpm, live, true);
      // Small RPM readout above, big speed in the middle.
      if (live) snprintf(num, sizeof(num), "%d", shownRpm);
      else snprintf(num, sizeof(num), "---");
      centerText(num, CX, CY - 85, 4, colorForRpm(rpm, live));
      centerText("RPM", CX, CY - 50, 2, C_TICK);
      speedText(num, sizeof(num), speedMph, live);
      centerText(num, CX, CY + 20, 10, live ? C_NORMAL : C_IDLE);
      centerText("MPH", CX, CY + 90, 3, C_TICK);
      drawStatus(state, CY + 125);
      break;
    }
    case GaugeScreen::RevsOnly: {
      drawArc(rpm, live, true);
      if (live) snprintf(num, sizeof(num), "%d", shownRpm);
      else snprintf(num, sizeof(num), "---");
      centerText(num, CX, CY - 5, 8, colorForRpm(rpm, live));
      centerText("RPM", CX, CY + 60, 3, C_TICK);
      drawStatus(state, CY + 115);
      break;
    }
    case GaugeScreen::SpeedOnly: {
      speedText(num, sizeof(num), speedMph, live);
      centerText(num, CX, CY - 10, 15, live ? C_NORMAL : C_IDLE);
      centerText("MPH", CX, CY + 95, 4, C_TICK);
      drawStatus(state, CY + 150);
      break;
    }
    default:
      break;
  }

  // Clock in the open gap at the bottom, below the ends of the arc.
  if (clockText != nullptr) {
    centerText(clockText, CX, CY + 180, 3, C_TICK);
  }

  // Message alert: green edge ring (unless the shift ring is showing) and a pop-up
  // over the middle of the screen. The arc and clock stay visible.
  if (alertText != nullptr) {
    const int bw = 330, bh = 120;
    const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
    cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
    cv->drawRoundRect(bx, by, bw, bh, 18, alertCol);
    cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, alertCol);
    centerText(alertTitle(alertType), CX, by + 30, 2, alertCol);
    centerText(alertText, CX, by + 78, 4, C_NORMAL);
  }

  cv->flush();
}

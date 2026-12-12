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
constexpr uint16_t C_DIM = rgb(70, 70, 80);       // the road not taken, on nav arrows
constexpr uint16_t C_ALERT = rgb(37, 211, 102);  // WhatsApp green
constexpr uint16_t C_CALL = rgb(0, 160, 255);    // phone call blue
constexpr uint16_t C_NAV = rgb(0, 200, 220);     // navigation teal

const char *alertTitle(char type) {
  switch (type) {
    case ALERT_CALL: return "INCOMING CALL";
    case ALERT_WA_CALL: return "WHATSAPP CALL";
    default: return "WHATSAPP";
  }
}

inline int16_t I(float v) { return (int16_t)lroundf(v); }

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
  cv->setTextWrap(false);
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

void ring(uint16_t col) {
  cv->fillCircle(CX, CY, CX - 1, col);
  cv->fillCircle(CX, CY, CX - 9, C_BLACK);
}

// Shift ring around the edge: steady amber above SHIFT, flashing red above REDLINE.
void drawShiftRing(float rpm, uint32_t nowMs) {
  if (rpm >= REDLINE_RPM) {
    if (((nowMs / 100) % 2) == 0) ring(C_RED);
  } else {
    ring(C_SHIFT);
  }
}

// Segmented arc plus ticks and 0..8 labels.
void drawArc(float rpm, bool live) {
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

// Gear indicator: a digit in a rounded box, centred on (cx, cy). Nothing for gear 0.
void drawGear(uint8_t gear, int cx, int cy, uint8_t size) {
  if (gear == 0) return;
  const int w = 5 * size + 20, h = 7 * size + 20;
  cv->drawRoundRect(cx - w / 2, cy - h / 2, w, h, 8, C_TICK);
  cv->drawRoundRect(cx - w / 2 + 1, cy - h / 2 + 1, w - 2, h - 2, 7, C_TICK);
  char g[3];
  snprintf(g, sizeof(g), "%u", (unsigned)gear);
  centerText(g, cx, cy, size, C_NORMAL);
}

// ---- navigation arrows ---------------------------------------------------------------

// A line of width w with a round cap at the far end (so polylines join smoothly).
void thickLine(float x0, float y0, float x1, float y1, float w, uint16_t col) {
  float dx = x1 - x0, dy = y1 - y0;
  float len = sqrtf(dx * dx + dy * dy);
  if (len < 0.5f) return;
  float nx = -dy / len * w / 2, ny = dx / len * w / 2;
  cv->fillTriangle(I(x0 + nx), I(y0 + ny), I(x1 + nx), I(y1 + ny), I(x1 - nx), I(y1 - ny), col);
  cv->fillTriangle(I(x0 + nx), I(y0 + ny), I(x1 - nx), I(y1 - ny), I(x0 - nx), I(y0 - ny), col);
  cv->fillCircle(I(x1), I(y1), I(w / 2), col);
}

// Thick polyline whose last point is the tip of an arrowhead.
void arrowPath(const float (*p)[2], int n, float s, uint16_t col) {
  const float w = s * 0.24f, headLen = s * 0.5f, headHalf = s * 0.42f;
  const float tx = p[n - 1][0], ty = p[n - 1][1];
  float dx = tx - p[n - 2][0], dy = ty - p[n - 2][1];
  float len = sqrtf(dx * dx + dy * dy);
  if (len < 0.5f) return;
  dx /= len;
  dy /= len;
  const float bx = tx - dx * headLen, by = ty - dy * headLen;  // base of the head

  cv->fillCircle(I(p[0][0]), I(p[0][1]), I(w / 2), col);
  for (int i = 0; i < n - 2; i++) thickLine(p[i][0], p[i][1], p[i + 1][0], p[i + 1][1], w, col);
  // Last segment stops a little inside the head so the joint is hidden.
  thickLine(p[n - 2][0], p[n - 2][1], bx + dx * 2, by + dy * 2, w, col);
  cv->fillTriangle(I(tx), I(ty), I(bx - dy * headHalf), I(by + dx * headHalf),
                   I(bx + dy * headHalf), I(by - dx * headHalf), col);
}

// Draws a maneuver icon centred on (cx, cy), roughly 2s x 2s.
void drawManeuver(int cx, int cy, float s, uint8_t code, uint8_t exitNum, uint16_t col) {
  const float w = s * 0.24f;
  const float bx = cx, by = cy + s;  // bottom of the approach stem
  switch (code) {
    case NAV_STRAIGHT: {
      const float p[][2] = {{bx, by}, {(float)cx, cy - s}};
      arrowPath(p, 2, s, col);
      break;
    }
    case NAV_LEFT:
    case NAV_RIGHT: {
      const float d = (code == NAV_LEFT) ? -1.f : 1.f;
      const float p[][2] = {{bx, by}, {(float)cx, (float)cy}, {cx + d * s, (float)cy}};
      arrowPath(p, 3, s, col);
      break;
    }
    case NAV_SLIGHT_LEFT:
    case NAV_SLIGHT_RIGHT:
    case NAV_KEEP_LEFT:
    case NAV_KEEP_RIGHT: {
      const bool left = (code == NAV_SLIGHT_LEFT || code == NAV_KEEP_LEFT);
      const float d = left ? -1.f : 1.f;
      const float jy = cy + s * 0.15f;
      if (code == NAV_KEEP_LEFT || code == NAV_KEEP_RIGHT) {
        thickLine(cx, jy, cx - d * s * 0.55f, cy - s * 0.85f, w * 0.7f, C_DIM);  // other branch
      }
      const float p[][2] = {{bx, by}, {(float)cx, jy}, {cx + d * s * 0.7f, cy - s * 0.8f}};
      arrowPath(p, 3, s, col);
      break;
    }
    case NAV_SHARP_LEFT:
    case NAV_SHARP_RIGHT: {
      const float d = (code == NAV_SHARP_LEFT) ? -1.f : 1.f;
      const float p[][2] = {{bx + d * -s * 0.25f, by},
                            {cx + d * -s * 0.25f, cy - s * 0.45f},
                            {cx + d * s * 0.6f, cy + s * 0.55f}};
      arrowPath(p, 3, s, col);
      break;
    }
    case NAV_MERGE: {
      thickLine(cx - s * 0.75f, cy + s, cx, cy, w * 0.7f, C_DIM);  // joining road
      const float p[][2] = {{bx, by}, {(float)cx, cy - s}};
      arrowPath(p, 2, s, col);
      break;
    }
    case NAV_UTURN: {
      // Up the left side, over the top, down the right (UK: U-turns go right).
      const float r = s * 0.42f, ay = cy - s * 0.2f;
      float p[12][2];
      int n = 0;
      p[n][0] = cx - r; p[n][1] = by; n++;
      for (int i = 0; i <= 8; i++) {  // 180..360 degrees passes over the top
        const float a = (180.0f + i * 22.5f) * DEG_TO_RAD;
        p[n][0] = cx + r * cosf(a);
        p[n][1] = ay + r * sinf(a);
        n++;
      }
      p[n][0] = cx + r; p[n][1] = cy + s * 0.65f; n++;
      arrowPath(const_cast<const float(*)[2]>(p), n, s, col);
      break;
    }
    case NAV_ROUNDABOUT: {
      const float rr = s * 0.52f, ry = cy - s * 0.15f;
      thickLine(bx, by, cx, ry + rr, w, col);  // approach
      cv->fillCircle(cx, I(ry), I(rr + w / 2), col);
      cv->fillCircle(cx, I(ry), I(rr - w / 2), C_BLACK);
      if (exitNum > 0) {
        char e[4];
        snprintf(e, sizeof(e), "%u", (unsigned)exitNum);
        centerText(e, cx, I(ry), s >= 70 ? 5 : 3, col);
      }
      break;
    }
    case NAV_DESTINATION: {
      const float px = cx - s * 0.35f;
      thickLine(px, by, px, cy - s, w * 0.8f, col);  // pole
      cv->fillTriangle(I(px), I(cy - s), I(px + s), I(cy - s * 0.6f), I(px), I(cy - s * 0.2f), col);
      break;
    }
    default:  // NAV_UNKNOWN: route active, instruction not recognised
      centerText("?", cx, cy, s >= 70 ? 10 : 6, col);
      break;
  }
}

// Distance text: Maps' own text if sent, otherwise formatted from metres (UK units).
void distText(const NavInfo &n, char *buf, size_t len) {
  if (n.dist[0]) {
    snprintf(buf, len, "%s", n.dist);
  } else if (n.metres == 0xFFFF) {
    buf[0] = 0;
  } else if (n.metres < 160) {
    snprintf(buf, len, "%u yd", (unsigned)(((n.metres * 1.0936f) + 5) / 10) * 10);
  } else {
    snprintf(buf, len, "%.1f mi", n.metres / 1609.34f);
  }
}

void drawNavScreen(const GaugeFrame &f, bool live) {
  if (f.nav == nullptr) {
    centerText("NO ROUTE", CX, CY - 20, 4, C_IDLE);
    centerText("Start Google Maps", CX, CY + 30, 2, C_TICK);
    drawStatus(f.state, CY + 150);
    return;
  }
  const NavInfo &n = *f.nav;
  char num[8], top[16], d[16];
  speedText(num, sizeof(num), f.speedMph, live);
  if (live && f.gear > 0) {
    snprintf(top, sizeof(top), "%s MPH  G%u", num, (unsigned)f.gear);
  } else {
    snprintf(top, sizeof(top), "%s MPH", num);
  }
  centerText(top, CX, CY - 185, 3, C_TICK);

  drawManeuver(CX, CY - 50, 85, n.maneuver, n.exitNum, C_NORMAL);
  distText(n, d, sizeof(d));
  if (d[0]) centerText(d, CX, CY + 70, 6, C_NORMAL);
  if (n.road[0]) centerText(n.road, CX, CY + 125, strlen(n.road) > 20 ? 2 : 3, C_TICK);
}

void drawNavPopup(const NavInfo &n) {
  const int bw = 380, bh = 150;
  const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
  cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
  cv->drawRoundRect(bx, by, bw, bh, 18, C_NAV);
  cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, C_NAV);
  drawManeuver(bx + 85, by + bh / 2, 48, n.maneuver, n.exitNum, C_NORMAL);
  char d[16];
  distText(n, d, sizeof(d));
  if (d[0]) centerText(d, bx + 262, by + 52, 4, C_NORMAL);
  if (n.road[0]) {
    char road[18];  // fits the right-hand part of the box at size 2
    snprintf(road, sizeof(road), "%s", n.road);
    centerText(road, bx + 262, by + 108, 2, C_TICK);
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

void gaugeDraw(const GaugeFrame &f) {
  const uint16_t alertCol = (f.alertType == ALERT_CALL) ? C_CALL : C_ALERT;
  const bool live = (f.state == GaugeState::Live || f.state == GaugeState::Demo);
  float rpm = live ? f.rpm : 0;
  if (rpm < 0) rpm = 0;
  if (rpm > MAX_RPM) rpm = MAX_RPM;

  cv->fillScreen(C_BLACK);
  // Edge rings are drawn first (as a filled disc then a black inner disc), so all
  // other content goes on top. The shift ring takes priority over the alert ring.
  if (live && rpm >= SHIFT_RPM) {
    drawShiftRing(rpm, f.nowMs);
  } else if (f.alertText != nullptr) {
    // Calls blink (2 Hz) to stand out from a message; messages are steady.
    const bool isCall = f.alertType == ALERT_CALL || f.alertType == ALERT_WA_CALL;
    if (!isCall || ((f.nowMs / 250) % 2) == 0) ring(alertCol);
  }

  char num[8];
  int shownRpm = ((int)(rpm + 5) / 10) * 10;

  switch (f.screen) {
    case GaugeScreen::SpeedAndRevs: {
      drawArc(rpm, live);
      // Small RPM readout above, big speed in the middle.
      if (live) snprintf(num, sizeof(num), "%d", shownRpm);
      else snprintf(num, sizeof(num), "---");
      centerText(num, CX, CY - 85, 4, colorForRpm(rpm, live));
      centerText("RPM", CX, CY - 50, 2, C_TICK);
      speedText(num, sizeof(num), f.speedMph, live);
      centerText(num, CX, CY + 20, 10, live ? C_NORMAL : C_IDLE);
      centerText("MPH", CX, CY + 90, 3, C_TICK);
      if (live) drawGear(f.gear, CX + 125, CY + 20, 6);  // right of the speed, inside the arc
      drawStatus(f.state, CY + 125);
      break;
    }
    case GaugeScreen::RevsOnly: {
      drawArc(rpm, live);
      if (live) snprintf(num, sizeof(num), "%d", shownRpm);
      else snprintf(num, sizeof(num), "---");
      centerText(num, CX, CY - 5, 8, colorForRpm(rpm, live));
      centerText("RPM", CX, CY + 60, 3, C_TICK);
      if (live) drawGear(f.gear, CX, CY + 118, 6);  // under RPM
      drawStatus(f.state, CY + 115);
      break;
    }
    case GaugeScreen::SpeedOnly: {
      speedText(num, sizeof(num), f.speedMph, live);
      centerText(num, CX, CY - 10, 15, live ? C_NORMAL : C_IDLE);
      centerText("MPH", CX, CY + 95, 4, C_TICK);
      if (live) drawGear(f.gear, CX, CY + 140, 4);  // under MPH
      drawStatus(f.state, CY + 150);
      break;
    }
    case GaugeScreen::Nav:
      drawNavScreen(f, live);
      break;
    default:
      break;
  }

  // Clock in the open gap at the bottom, below the ends of the arc.
  if (f.clockText != nullptr) {
    centerText(f.clockText, CX, CY + 180, 3, C_TICK);
  }

  // Pop-ups over the middle of the screen. A message or call wins over a turn.
  if (f.alertText != nullptr) {
    const int bw = 330, bh = 120;
    const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
    cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
    cv->drawRoundRect(bx, by, bw, bh, 18, alertCol);
    cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, alertCol);
    centerText(alertTitle(f.alertType), CX, by + 30, 2, alertCol);
    centerText(f.alertText, CX, by + 78, 4, C_NORMAL);
  } else if (f.navPopup && f.nav != nullptr && f.screen != GaugeScreen::Nav) {
    drawNavPopup(*f.nav);
  }

  cv->flush();
}

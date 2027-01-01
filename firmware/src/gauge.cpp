#include "gauge.h"

#include <Arduino_GFX_Library.h>
#include <math.h>

#include "config.h"
#include "fonts/FreeMonoBold12pt7b.h"
#include "fonts/FreeMonoBold24pt7b.h"
#include "fonts/FreeMonoBold9pt7b.h"
#include "fonts/FreeSerifBold12pt7b.h"
#include "fonts/FreeSerifBold18pt7b.h"
#include "fonts/FreeSerifItalic9pt7b.h"
#include "fonts/Montserrat_Bold_28.h"
#include "fonts/Montserrat_Bold_52.h"
#include "fonts/Montserrat_Bold_36.h"
#include "fonts/Montserrat_Medium_24.h"
#include "fonts/Montserrat_NumBold_100.h"
#include "fonts/Montserrat_NumBold_150.h"
#include "fonts/Montserrat_NumBold_40.h"
#include "fonts/Montserrat_NumBold_52.h"
#include "fonts/Montserrat_NumBold_80.h"
#include "fonts/Montserrat_NumBold_90.h"
#include "fonts/Montserrat_NumMedium_30.h"
#include "fonts/Montserrat_SemiBold_18.h"
#include "icons/weather_icons.h"
#include "pin_config.h"
#include "rpm_link.h"  // ALERT_* types

namespace {

Arduino_DataBus *bus = new Arduino_ESP32QSPI(
    LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 *panel = new Arduino_CO5300(
    bus, LCD_RESET, 0 /* rotation */, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
// Full-frame buffer in PSRAM; drawn off-screen then pushed to the panel (no flicker).
//
// Sending a whole 466 x 466 frame takes about 87 ms on this board, so this canvas also records
// which 16 x 16 pixel tiles every drawing call touches. The retro screen uses that to send
// only the tiles that changed. Every drawing call ends in one of the overrides below, so
// nothing drawn can be missed. Rotation 0 only.
class TrackedCanvas : public Arduino_Canvas {
 public:
  static constexpr int T = 16;
  static constexpr int TX = (LCD_WIDTH + T - 1) / T;
  static constexpr int TY = (LCD_HEIGHT + T - 1) / T;
  using Tiles = uint8_t[TY][TX];

  Tiles dirty = {};  // tiles drawn on since clearDirty()

  TrackedCanvas(int16_t w, int16_t h, Arduino_G *output) : Arduino_Canvas(w, h, output) {}
  using Arduino_Canvas::draw16bitRGBBitmap;

  void clearDirty() { memset(dirty, 0, sizeof(dirty)); }

  void mark(int x, int y, int w, int h) {
    if (w < 0) { x += w + 1; w = -w; }
    if (h < 0) { y += h + 1; h = -h; }
    int x1 = x + w - 1, y1 = y + h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > LCD_WIDTH - 1) x1 = LCD_WIDTH - 1;
    if (y1 > LCD_HEIGHT - 1) y1 = LCD_HEIGHT - 1;
    if (x > x1 || y > y1) return;
    for (int ty = y / T; ty <= y1 / T; ty++)
      for (int tx = x / T; tx <= x1 / T; tx++) dirty[ty][tx] = 1;
  }

  void writePixelPreclipped(int16_t x, int16_t y, uint16_t c) override {
    Arduino_Canvas::writePixelPreclipped(x, y, c);
    mark(x, y, 1, 1);
  }
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override {
    Arduino_Canvas::writeFastVLine(x, y, h, c);
    mark(x, y, 1, h);
  }
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override {
    Arduino_Canvas::writeFastHLine(x, y, w, c);
    mark(x, y, w, 1);
  }
  void writeFillRectPreclipped(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override {
    Arduino_Canvas::writeFillRectPreclipped(x, y, w, h, c);
    mark(x, y, w, h);
  }
  void draw16bitRGBBitmap(int16_t x, int16_t y, uint16_t *bitmap, int16_t w, int16_t h) override {
    Arduino_Canvas::draw16bitRGBBitmap(x, y, bitmap, w, h);
    mark(x, y, w, h);
  }
  void draw16bitRGBBitmapWithTranColor(int16_t x, int16_t y, uint16_t *bitmap, uint16_t tran,
                                       int16_t w, int16_t h) override {
    Arduino_Canvas::draw16bitRGBBitmapWithTranColor(x, y, bitmap, tran, w, h);
    mark(x, y, w, h);
  }
  void draw16bitBeRGBBitmap(int16_t x, int16_t y, uint16_t *bitmap, int16_t w, int16_t h) override {
    Arduino_Canvas::draw16bitBeRGBBitmap(x, y, bitmap, w, h);
    mark(x, y, w, h);
  }
  void drawIndexedBitmap(int16_t x, int16_t y, uint8_t *bitmap, uint16_t *idx, int16_t w,
                         int16_t h, int16_t x_skip = 0) override {
    Arduino_Canvas::drawIndexedBitmap(x, y, bitmap, idx, w, h, x_skip);
    mark(x, y, w, h);
  }
  void drawIndexedBitmap(int16_t x, int16_t y, uint8_t *bitmap, uint16_t *idx, uint8_t chroma,
                         int16_t w, int16_t h, int16_t x_skip = 0) override {
    Arduino_Canvas::drawIndexedBitmap(x, y, bitmap, idx, chroma, w, h, x_skip);
    mark(x, y, w, h);
  }

  // Copies the tiles in `set` from `src` (a frame-sized buffer) into this canvas.
  void restoreTiles(const uint16_t *src, const Tiles &set) {
    for (int ty = 0; ty < TY; ty++) {
      for (int tx = 0; tx < TX;) {
        if (!set[ty][tx]) { tx++; continue; }
        int run = tx;
        while (run < TX && set[ty][run]) run++;
        const int x0 = tx * T, x1 = min(run * T, (int)LCD_WIDTH);
        const int y0 = ty * T, y1 = min(y0 + T, (int)LCD_HEIGHT);
        for (int y = y0; y < y1; y++)
          memcpy(_framebuffer + (size_t)y * LCD_WIDTH + x0, src + (size_t)y * LCD_WIDTH + x0,
                 (size_t)(x1 - x0) * sizeof(uint16_t));
        tx = run;
      }
    }
  }

  // Sends only the tiles in `set` to the panel: for each row of tiles, one rectangle from the
  // first to the last marked tile. Returns false if it could not (then flush everything).
  bool flushTiles(const Tiles &set) {
    if (_framebuffer == nullptr || _output == nullptr) return false;
    if (band_ == nullptr) band_ = (uint16_t *)malloc((size_t)T * LCD_WIDTH * sizeof(uint16_t));
    if (band_ == nullptr) return false;
    for (int ty = 0; ty < TY; ty++) {
      int first = -1, last = -1;
      for (int tx = 0; tx < TX; tx++) {
        if (set[ty][tx]) {
          if (first < 0) first = tx;
          last = tx;
        }
      }
      if (first < 0) continue;
      const int x0 = first * T, x1 = min((last + 1) * T, (int)LCD_WIDTH);
      const int y0 = ty * T, h = min(T, (int)LCD_HEIGHT - y0), w = x1 - x0;
      for (int r = 0; r < h; r++)
        memcpy(band_ + (size_t)r * w, _framebuffer + (size_t)(y0 + r) * LCD_WIDTH + x0,
               (size_t)w * sizeof(uint16_t));
      _output->draw16bitRGBBitmap(x0, y0, band_, w, h);
    }
    return true;
  }

 private:
  uint16_t *band_ = nullptr;
};

TrackedCanvas *cv = new TrackedCanvas(LCD_WIDTH, LCD_HEIGHT, panel);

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
constexpr uint16_t C_WHITE = rgb(255, 255, 255);  // text on solid red / green banners

// Theme colours. These change between dark and light mode (see setTheme), so they are
// plain variables, not constants. C_BLACK is the screen background in either mode.
// Dark mode is chosen to stay readable in direct sunlight: greys are kept light, and the
// blues (which look dull outdoors) are lifted towards cyan / light blue.
uint16_t C_BLACK = 0x0000;
uint16_t C_OFF = rgb(45, 45, 52);
uint16_t C_NORMAL = rgb(245, 245, 245);
uint16_t C_SHIFT = rgb(255, 170, 0);
uint16_t C_RED = rgb(255, 70, 50);
uint16_t C_IDLE = rgb(165, 165, 175);
uint16_t C_TICK = rgb(215, 215, 225);   // labels and secondary text
uint16_t C_DIM = rgb(115, 115, 125);    // the road not taken, on nav arrows
uint16_t C_ALERT = rgb(60, 235, 120);   // WhatsApp green
uint16_t C_CALL = rgb(100, 205, 255);   // phone call blue
uint16_t C_NAV = rgb(70, 235, 245);     // navigation teal
uint16_t C_RAIN = rgb(130, 195, 255);
uint16_t C_ICE = rgb(150, 235, 255);
uint16_t C_GOOD = rgb(110, 230, 130);
bool g_light = false;

// Light mode: dark text on an off-white background. The accent colours are darker than in
// dark mode, because amber and light green are hard to read on white.
void setTheme(bool light) {
  g_light = light;
  if (light) {
    C_BLACK = rgb(246, 246, 242);
    C_OFF = rgb(214, 214, 220);
    C_NORMAL = rgb(18, 18, 22);
    C_SHIFT = rgb(222, 118, 0);
    C_RED = rgb(210, 30, 25);
    C_IDLE = rgb(120, 120, 130);
    C_TICK = rgb(62, 62, 72);
    C_DIM = rgb(160, 160, 170);
    C_ALERT = rgb(0, 150, 70);
    C_CALL = rgb(0, 110, 200);
    C_NAV = rgb(0, 135, 155);
    C_RAIN = rgb(20, 100, 200);
    C_ICE = rgb(0, 125, 165);
    C_GOOD = rgb(20, 140, 55);
  } else {
    C_BLACK = 0x0000;
    C_OFF = rgb(45, 45, 52);
    C_NORMAL = rgb(245, 245, 245);
    C_SHIFT = rgb(255, 170, 0);
    C_RED = rgb(255, 70, 50);
    C_IDLE = rgb(165, 165, 175);
    C_TICK = rgb(215, 215, 225);
    C_DIM = rgb(115, 115, 125);
    C_ALERT = rgb(60, 235, 120);
    C_CALL = rgb(100, 205, 255);
    C_NAV = rgb(70, 235, 245);
    C_RAIN = rgb(130, 195, 255);
    C_ICE = rgb(150, 235, 255);
    C_GOOD = rgb(110, 230, 130);
  }
}

// Retro screen palette: cream markings on black, red-orange needle, chrome bezel.
constexpr uint16_t C_CREAM = rgb(240, 230, 200);
constexpr uint16_t C_CREAM_DIM = rgb(175, 165, 135);
constexpr uint16_t C_NEEDLE = rgb(235, 80, 35);
constexpr uint16_t C_CHROME_HI = rgb(215, 215, 222);
constexpr uint16_t C_CHROME_MID = rgb(140, 140, 148);
constexpr uint16_t C_CHROME_LO = rgb(55, 55, 62);
constexpr uint16_t C_ODO_BG = rgb(20, 20, 22);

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

// Same as centerText but with a smooth GFX font (size 1); resets to the built-in font after.
void centerTextF(const GFXfont *font, const char *s, int cx, int cy, uint16_t col) {
  int16_t x1, y1;
  uint16_t w, h;
  cv->setFont(font);
  cv->setTextSize(1);
  cv->setTextWrap(false);
  cv->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  cv->setCursor(cx - (int)w / 2 - x1, cy - (int)h / 2 - y1);
  cv->setTextColor(col);
  cv->print(s);
  cv->setFont((const GFXfont *)nullptr);
}

constexpr int TEXT_BUF = 56;  // room for a line of text plus "..."

// Width in pixels of s in a GFX font.
int fontTextWidth(const GFXfont *font, const char *s) {
  int16_t x1, y1;
  uint16_t w, h;
  cv->setFont(font);
  cv->setTextSize(1);
  cv->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  cv->setFont((const GFXfont *)nullptr);
  return (int)w;
}

// Text centred on cx with its baseline at baselineY, so lines with and without descenders
// (g, y, p) still line up. centerTextF centres on the letters' own height instead.
void baselineTextF(const GFXfont *font, const char *s, int cx, int baselineY, uint16_t col) {
  int16_t x1, y1;
  uint16_t w, h;
  cv->setFont(font);
  cv->setTextSize(1);
  cv->setTextWrap(false);
  cv->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  cv->setCursor(cx - (int)w / 2 - x1, baselineY);
  cv->setTextColor(col);
  cv->print(s);
  cv->setFont((const GFXfont *)nullptr);
}

// Shortens s (capacity TEXT_BUF) until s + "..." fits maxW pixels, then adds the "...".
void ellipsize(const GFXfont *font, char *s, int maxW) {
  char tmp[TEXT_BUF + 4];
  int len = (int)strlen(s);
  while (len > 0) {
    while (len > 0 && s[len - 1] == ' ') len--;
    snprintf(tmp, sizeof(tmp), "%.*s...", len, s);
    if (fontTextWidth(font, tmp) <= maxW) break;
    len--;
  }
  snprintf(s, TEXT_BUF, "%s", tmp);
}

// Splits s into at most maxLines lines no wider than maxW pixels, breaking at spaces where it
// can. If text is left over, the last line ends in "...". Returns the number of lines.
int wrapPx(const GFXfont *font, const char *s, int maxW, char lines[][TEXT_BUF], int maxLines) {
  int n = 0;
  const char *p = s;
  while (*p && n < maxLines) {
    while (*p == ' ') p++;
    if (!*p) break;
    const int len = (int)strlen(p);
    char tmp[TEXT_BUF];
    int fit = 0, lastWordEnd = 0;
    for (int i = 1; i <= len && i < TEXT_BUF - 1; i++) {
      memcpy(tmp, p, i);
      tmp[i] = 0;
      if (fontTextWidth(font, tmp) > maxW) break;
      fit = i;
      if (p[i] == ' ' || p[i] == 0) lastWordEnd = i;
    }
    int cut = fit == len ? len : (lastWordEnd > 0 ? lastWordEnd : (fit > 0 ? fit : 1));
    while (cut > 1 && p[cut - 1] == ' ') cut--;
    memcpy(lines[n], p, cut);
    lines[n][cut] = 0;
    n++;
    p += cut;
  }
  while (*p == ' ') p++;
  if (*p && n > 0) ellipsize(font, lines[n - 1], maxW);
  return n;
}

// Fits a line into maxW pixels (cut with "...") and remembers the result, because measuring
// text a character at a time is too slow to repeat every frame. One slot per call site.
struct FitSlot {
  char src[TEXT_BUF] = {0};
  char out[TEXT_BUF] = {0};
};
const char *fitText(FitSlot &slot, const GFXfont *font, const char *s, int maxW) {
  if (strcmp(slot.src, s) != 0) {
    snprintf(slot.src, TEXT_BUF, "%s", s);
    snprintf(slot.out, TEXT_BUF, "%s", s);
    if (fontTextWidth(font, slot.out) > maxW) ellipsize(font, slot.out, maxW);
  }
  return slot.out;
}

// Small heading at the top of a screen.
void screenTitle(const char *s) {
  baselineTextF(&Montserrat_SemiBold_18, s, CX, CY - 165, C_TICK);
}

uint16_t colorForRpm(float rpm, bool live) {
  if (!live) return C_IDLE;
  if (rpm >= REDLINE_RPM) return C_RED;
  if (rpm >= SHIFT_RPM) return C_SHIFT;
  return C_NORMAL;
}

// Fills the ring between radii rIn and rOut around the screen centre, touching only the
// ring's own pixels (two short spans per row) instead of filling whole discs.
void fillAnnulus(int rIn, int rOut, uint16_t col) {
  const int ro2 = rOut * rOut, ri2 = rIn * rIn;
  for (int dy = -rOut; dy <= rOut; dy++) {
    const int xo = (int)sqrtf((float)(ro2 - dy * dy));
    if (dy * dy < ri2) {
      const int xi = (int)ceilf(sqrtf((float)(ri2 - dy * dy)));
      if (xo >= xi) {
        cv->drawFastHLine(CX - xo, CY + dy, xo - xi + 1, col);
        cv->drawFastHLine(CX + xi, CY + dy, xo - xi + 1, col);
      }
    } else {
      cv->drawFastHLine(CX - xo, CY + dy, 2 * xo + 1, col);
    }
  }
}

void ring(uint16_t col) { fillAnnulus(CX - 9, CX - 1, col); }

// Edge ring state for this frame. Shift light wins over alerts:
//  - steady amber above SHIFT, red flashing at 5 Hz above REDLINE;
//  - otherwise an alert colour (calls blink at 2 Hz, messages are steady).
// Returns false when no ring should show this frame.
bool ringState(const GaugeFrame &f, float rpm, bool live, uint16_t alertCol, uint16_t &col) {
  if (live && rpm >= REDLINE_RPM) {
    col = C_RED;
    return ((f.nowMs / 100) % 2) == 0;
  }
  if (live && rpm >= SHIFT_RPM) {
    col = C_SHIFT;
    return true;
  }
  if (f.alertText != nullptr) {
    col = alertCol;
    const bool isCall = f.alertType == ALERT_CALL || f.alertType == ALERT_WA_CALL;
    return !isCall || ((f.nowMs / 250) % 2) == 0;
  }
  return false;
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
    centerTextF(&Montserrat_Medium_24, lbl, xl, yl, tc);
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
      centerTextF(&Montserrat_SemiBold_18, "WAITING FOR PHONE", CX, y, C_IDLE);
      break;
    case GaugeState::NoData:
      centerTextF(&Montserrat_SemiBold_18, "NO DATA", CX, y, C_SHIFT);
      break;
    case GaugeState::Demo:
      centerTextF(&Montserrat_SemiBold_18, "DEMO", CX, y, C_SHIFT);
      break;
    default:
      break;
  }
}

// The retro screen keeps its original status text style.
void drawStatusRetro(GaugeState state, int y) {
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
  centerTextF(size >= 6 ? &Montserrat_NumBold_52 : &Montserrat_NumBold_40, g, cx, cy, C_NORMAL);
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
        centerTextF(s >= 70 ? &Montserrat_Bold_52 : &Montserrat_Bold_28, e, cx, I(ry), col);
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
      centerTextF(s >= 70 ? &Montserrat_Bold_52 : &Montserrat_Bold_36, "?", cx, cy, col);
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

// Mixes two RGB565 colours: a = 0 gives bg, a = 255 gives fg.
uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t a) {
  const int r = ((bg >> 11) * (255 - a) + (fg >> 11) * a) / 255;
  const int g = (((bg >> 5) & 0x3F) * (255 - a) + ((fg >> 5) & 0x3F) * a) / 255;
  const int b = ((bg & 0x1F) * (255 - a) + (fg & 0x1F) * a) / 255;
  return (uint16_t)((r << 11) | (g << 5) | b);
}

// Google Maps' turn arrow, turned from the 8-bit mask into colour pixels: full size for the
// nav screen and half size for the pop-up. Rebuilt only when a new arrow arrives or the
// theme changes, because blending every pixel each frame would slow the screen down.
struct NavIconCache {
  uint16_t *big = nullptr;    // NAV_ICON_MAX x NAV_ICON_MAX
  uint16_t *small = nullptr;  // half that
  uint32_t seq = 0;
  bool light = false;
  bool valid = false;
  uint8_t w = 0, h = 0;
};
NavIconCache g_navIconCache;

// Draws the arrow centred on (cx, cy). Returns false if there is none to draw.
bool drawNavIcon(const GaugeFrame &f, int cx, int cy, bool half) {
  if (f.navIcon == nullptr || f.navIconW == 0 || f.navIconH == 0) return false;
  NavIconCache &c = g_navIconCache;
  if (c.big == nullptr) {
    c.big = (uint16_t *)ps_malloc((size_t)NAV_ICON_MAX * NAV_ICON_MAX * 2);
    c.small = (uint16_t *)ps_malloc((size_t)(NAV_ICON_MAX / 2) * (NAV_ICON_MAX / 2) * 2);
    if (c.big == nullptr || c.small == nullptr) return false;
  }
  if (!c.valid || c.seq != f.navIconSeq || c.light != g_light) {
    const int w = f.navIconW, h = f.navIconH;
    for (int i = 0; i < w * h; i++) c.big[i] = blend565(C_BLACK, C_NORMAL, f.navIcon[i]);
    const int sw = w / 2, sh = h / 2;
    for (int y = 0; y < sh; y++) {
      for (int x = 0; x < sw; x++) {
        const uint8_t *p = f.navIcon + (2 * y) * w + 2 * x;
        const int a = (p[0] + p[1] + p[w] + p[w + 1] + 2) / 4;
        c.small[y * sw + x] = blend565(C_BLACK, C_NORMAL, (uint8_t)a);
      }
    }
    c.w = (uint8_t)w;
    c.h = (uint8_t)h;
    c.seq = f.navIconSeq;
    c.light = g_light;
    c.valid = true;
  }
  const int w = half ? c.w / 2 : c.w, h = half ? c.h / 2 : c.h;
  cv->draw16bitRGBBitmap(cx - w / 2, cy - h / 2, half ? c.small : c.big, w, h);
  return true;
}
void drawNavScreen(const GaugeFrame &f, bool live) {
  if (f.nav == nullptr) {
    centerTextF(&Montserrat_Bold_36, "NO ROUTE", CX, CY - 20, C_IDLE);
    centerTextF(&Montserrat_Medium_24, "Start Google Maps", CX, CY + 30, C_TICK);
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
  centerTextF(&Montserrat_Medium_24, top, CX, CY - 185, C_TICK);
  // Trip line: time left, distance left, arrival time, as Maps shows them.
  if (n.trip[0]) {
    static FitSlot tripSlot;
    centerTextF(&Montserrat_SemiBold_18, fitText(tripSlot, &Montserrat_SemiBold_18, n.trip, 320), CX,
                CY - 152, C_NAV);
  }

  // Google's own arrow when the phone has sent it, otherwise the gauge's drawn one.
  if (!drawNavIcon(f, CX, CY - 50, false)) {
    drawManeuver(CX, CY - 50, 85, n.maneuver, n.exitNum, C_NORMAL);
  }
  distText(n, d, sizeof(d));
  if (d[0]) centerTextF(&Montserrat_Bold_52, d, CX, CY + 70, C_NORMAL);
  if (n.road[0]) {
    static FitSlot roadSlot;  // the road changes rarely, so measure it only when it does
    centerTextF(&Montserrat_Medium_24, fitText(roadSlot, &Montserrat_Medium_24, n.road, 380), CX,
                CY + 125, C_TICK);
  }
}

void drawNavPopup(const GaugeFrame &f, const NavInfo &n) {
  const int bw = 380, bh = 150;
  const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
  cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
  cv->drawRoundRect(bx, by, bw, bh, 18, C_NAV);
  cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, C_NAV);
  if (!drawNavIcon(f, bx + 85, by + bh / 2, true)) {
    drawManeuver(bx + 85, by + bh / 2, 48, n.maneuver, n.exitNum, C_NORMAL);
  }
  char d[16];
  distText(n, d, sizeof(d));
  if (d[0]) centerTextF(&Montserrat_Bold_36, d, bx + 262, by + 52, C_NORMAL);
  if (n.road[0]) {
    char road[18];  // fits the right-hand part of the box at size 2
    snprintf(road, sizeof(road), "%s", n.road);
    centerTextF(&Montserrat_SemiBold_18, road, bx + 262, by + 108, C_TICK);
  }
}

// ---- weather screen -----------------------------------------------------------------

// Meteocons icon (pre-blended onto black), centred on (cx, cy).
void drawWeatherIcon(uint8_t code, bool isDay, int cx, int cy) {
  // Arduino_GFX takes a non-const pointer here but only reads it; the icons live in flash.
  uint16_t *bmp = const_cast<uint16_t *>(WEATHER_ICONS[weatherIconId(code, isDay)]);
  // The icons are pre-blended onto black, so in light mode they sit on a dark rounded tile.
  if (g_light) {
    const int half = WEATHER_ICON_SIZE / 2;  // same size as the icon, so it clears the text
    cv->fillRoundRect(cx - half, cy - half, 2 * half, 2 * half, 28, 0x0000);
  }
  cv->draw16bitRGBBitmap(cx - WEATHER_ICON_SIZE / 2, cy - WEATHER_ICON_SIZE / 2, bmp,
                         WEATHER_ICON_SIZE, WEATHER_ICON_SIZE);
}

// Temperature as a big number with a degree ring after it, centred on (cx, cy).
void drawTemperature(int t, int cx, int cy, const GFXfont *font, uint16_t col) {
  char s[6];
  snprintf(s, sizeof(s), "%d", t);
  int16_t x1, y1;
  uint16_t w, h;
  cv->setFont(font);
  cv->setTextSize(1);
  cv->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  cv->setFont((const GFXfont *)nullptr);
  const int ring = (int)h / 9 + 2, gap = (int)h / 10 + 2;
  const int total = (int)w + gap + 2 * ring;
  const int numCx = cx - total / 2 + (int)w / 2;
  centerTextF(font, s, numCx, cy, col);
  const int rx = cx - total / 2 + (int)w + gap + ring, ry = cy - (int)h / 2 + ring;
  for (int k = 0; k < 3; k++) cv->drawCircle(rx, ry, ring - k, col);
}

void drawWeatherScreen(const GaugeFrame &f) {
  if (f.weather == nullptr) {
    centerTextF(&Montserrat_Bold_36, "NO WEATHER", CX, CY - 20, C_IDLE);
    centerTextF(&Montserrat_Medium_24, "Needs phone location", CX, CY + 30, C_TICK);
    centerTextF(&Montserrat_Medium_24, "and internet", CX, CY + 62, C_TICK);
    return;
  }
  const WeatherInfo &w = *f.weather;
  const bool ice = w.tempC <= 3;

  baselineTextF(&Montserrat_SemiBold_18, weatherName(w.code), CX, CY - 168, ice ? C_ICE : C_TICK);
  drawWeatherIcon(w.code, w.isDay, CX, CY - 91);  // 150 px: from under the title to above the temperature
  drawTemperature(w.tempC, CX, CY + 20, &Montserrat_NumBold_90, ice ? C_ICE : C_NORMAL);

  char line[40];
  snprintf(line, sizeof(line), "Feels %d   Wind %u-%u mph", w.feelsC, w.windMph, w.gustMph);
  centerTextF(&Montserrat_Medium_24, line, CX, CY + 78, C_TICK);

  // The line that matters most on a bike: is rain coming?
  uint16_t rc = C_GOOD;
  if (w.rainInMin == 0) {
    snprintf(line, sizeof(line), "RAINING NOW");
    rc = C_RAIN;
  } else if (w.rainInMin != 255) {
    snprintf(line, sizeof(line), "RAIN IN %u MIN", w.rainInMin);
    rc = C_RAIN;
  } else if (w.rainProb3h >= 40) {
    snprintf(line, sizeof(line), "%u%% RAIN NEXT 3H", w.rainProb3h);
    rc = C_RAIN;
  } else {
    snprintf(line, sizeof(line), "DRY NEXT 3H");
  }
  centerTextF(&Montserrat_Bold_28, line, CX, CY + 115, rc);

  if (ice) {
    centerTextF(&Montserrat_Bold_28, "ICE RISK", CX, CY + 150, C_ICE);
  } else if (f.weatherAgeMin > 30) {
    snprintf(line, sizeof(line), "Updated %u min ago", f.weatherAgeMin);
    centerTextF(&Montserrat_Medium_24, line, CX, CY + 150, C_IDLE);
  } else {
    snprintf(line, sizeof(line), "High %d   Low %d", w.highC, w.lowC);
    centerTextF(&Montserrat_Medium_24, line, CX, CY + 150, C_TICK);
  }
}

// ---- trip screen --------------------------------------------------------------------

void hoursMinutes(char *buf, size_t n, uint16_t min) {
  snprintf(buf, n, "%u:%02u", (unsigned)(min / 60), (unsigned)(min % 60));
}

void drawTripScreen(const GaugeFrame &f) {
  screenTitle("TRIP");
  if (f.trip == nullptr) {
    centerTextF(&Montserrat_Bold_28, "NO TRIP DATA", CX, CY - 20, C_IDLE);
    centerTextF(&Montserrat_Medium_24, "Start the phone app", CX, CY + 20, C_TICK);
    return;
  }
  const TripInfo &t = *f.trip;
  char s[16];

  // Distance, big, in miles with one decimal.
  snprintf(s, sizeof(s), "%lu.%lu", (unsigned long)(t.centiMiles / 100),
           (unsigned long)((t.centiMiles % 100) / 10));
  centerTextF(&Montserrat_NumBold_80, s, CX, CY - 100, C_NORMAL);
  centerTextF(&Montserrat_SemiBold_18, "MILES", CX, CY - 45, C_TICK);

  // Two columns: ride time | max speed.
  cv->drawFastVLine(CX, CY - 5, 75, C_DIM);
  centerTextF(&Montserrat_SemiBold_18, "RIDE TIME", CX - 95, CY + 5, C_TICK);
  hoursMinutes(s, sizeof(s), t.rideMin);
  centerTextF(&Montserrat_NumBold_52, s, CX - 95, CY + 45, C_NORMAL);
  centerTextF(&Montserrat_SemiBold_18, "MAX MPH", CX + 95, CY + 5, C_TICK);
  snprintf(s, sizeof(s), "%u", (unsigned)t.maxMph);
  centerTextF(&Montserrat_NumBold_52, s, CX + 95, CY + 45, C_NORMAL);

  // Moving time, so stops at lights or the cafe do not hide how long you actually rode.
  char line[32];
  hoursMinutes(s, sizeof(s), t.movingMin);
  snprintf(line, sizeof(line), "Moving %s", s);
  centerTextF(&Montserrat_Medium_24, line, CX, CY + 108, C_TICK);
  if (!t.started) centerTextF(&Montserrat_Medium_24, "starts when you ride", CX, CY + 145, C_IDLE);
}

// ---- engine status screen -------------------------------------------------------------

// Coolant temperature with a warm-up message, and the battery voltage.
void drawEngineScreen(const GaugeFrame &f) {
  screenTitle("ENGINE");
  const EngineInfo *e = f.engine;
  if (e == nullptr || (!e->coolantValid && !e->voltsValid)) {
    centerTextF(&Montserrat_Bold_28, "NO ENGINE DATA", CX, CY - 20, C_IDLE);
    centerTextF(&Montserrat_Medium_24, "Needs the bike connected", CX, CY + 20, C_TICK);
    return;
  }

  if (e->coolantValid) {
    const int c = e->coolantC;
    const bool hot = f.engineWarn == EngineWarn::Overheat || c >= ENGINE_HOT_C;
    const bool warm = c >= ENGINE_WARM_C;
    const uint16_t col = hot ? C_RED : warm ? C_GOOD : C_SHIFT;
    drawTemperature(c, CX, CY - 100, &Montserrat_NumBold_90, col);
    centerTextF(&Montserrat_Bold_36, hot ? "OVERHEATING" : warm ? "WARMED UP" : "WARMING UP", CX,
                CY - 22, col);
    centerTextF(&Montserrat_Medium_24,
                hot ? "Stop and let it cool" : warm ? "Ready to ride" : "Go easy on the revs", CX,
                CY + 14, C_TICK);

    // Warm-up bar: fills from 20 C up to the warmed-up temperature.
    const int bx = CX - 120, by = CY + 44, bw = 240, bh = 12;
    float frac = (c - 20.0f) / (ENGINE_WARM_C - 20.0f);
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    cv->drawRect(bx, by, bw, bh, C_DIM);
    cv->fillRect(bx + 2, by + 2, (int)((bw - 4) * frac), bh - 4, col);
  } else {
    centerTextF(&Montserrat_Bold_36, "COOLANT ---", CX, CY - 60, C_IDLE);
  }

  char s[16];
  const bool lowV = f.engineWarn == EngineWarn::LowVoltage;
  centerTextF(&Montserrat_SemiBold_18, lowV ? "LOW VOLTAGE" : "BATTERY", CX, CY + 88,
              lowV ? C_RED : C_TICK);
  if (e->voltsValid) {
    snprintf(s, sizeof(s), "%u.%u V", (unsigned)(e->decivolts / 10), (unsigned)(e->decivolts % 10));
    centerTextF(&Montserrat_Bold_36, s, CX, CY + 125, lowV ? C_RED : C_NORMAL);
  } else {
    centerTextF(&Montserrat_Bold_36, "--.- V", CX, CY + 125, C_IDLE);
  }
}

// ---- battery screen (the gauge's own battery) -------------------------------------------

void drawBatteryScreen(const GaugeFrame &f) {
  screenTitle("BATTERY");
  const BatteryInfo *b = f.battery;
  if (b == nullptr || !b->pmuOk) {
    centerTextF(&Montserrat_Bold_28, "NO BATTERY DATA", CX, CY - 20, C_IDLE);
    centerTextF(&Montserrat_Medium_24, "Power chip not found", CX, CY + 20, C_TICK);
    return;
  }
  if (!b->present) {
    centerTextF(&Montserrat_Bold_36, "NO BATTERY", CX, CY - 20, C_IDLE);
    centerTextF(&Montserrat_Medium_24,
                b->vbusIn ? "Running on external power" : "Fit a 3.7 V cell to use this", CX,
                CY + 25, C_TICK);
    return;
  }

  const uint16_t col = b->percent <= 15 ? C_RED : b->percent <= 40 ? C_SHIFT : C_GOOD;

  // Battery outline with a terminal nub, filled to the charge level.
  const int bw = 200, bh = 80, bx = CX - bw / 2 - 6, by = CY - 125;
  cv->drawRoundRect(bx, by, bw, bh, 10, C_NORMAL);
  cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 9, C_NORMAL);
  cv->fillRect(bx + bw, by + bh / 2 - 18, 12, 36, C_NORMAL);
  const int fillW = (bw - 12) * b->percent / 100;
  if (fillW > 0) cv->fillRoundRect(bx + 6, by + 6, fillW, bh - 12, 6, col);

  char s[16];
  snprintf(s, sizeof(s), "%u%%", (unsigned)b->percent);
  centerTextF(&Montserrat_NumBold_80, s, CX, CY + 20, col);

  const char *state = b->full ? "FULL" : b->charging ? "CHARGING" : "ON BATTERY";
  centerTextF(&Montserrat_Bold_28, state, CX, CY + 85, (b->full || b->charging) ? C_GOOD : C_TICK);

  snprintf(s, sizeof(s), "%u.%02u V", (unsigned)(b->millivolts / 1000), (unsigned)((b->millivolts % 1000) / 10));
  centerTextF(&Montserrat_Medium_24, s, CX, CY + 120, C_TICK);
}

// ---- music screen (what the phone is playing) --------------------------------------------

constexpr int MUSIC_MAX_W = 370;  // widest line, in pixels, that sits inside the round screen

// How the current track is laid out. Worked out only when the track changes, because
// measuring text a character at a time is too slow to repeat every frame.
struct MusicLayout {
  bool big = true;  // short title: one line in the large font
  int n = 0;
  char lines[2][TEXT_BUF] = {{0}, {0}};
  char artist[TEXT_BUF] = {0};
};

void layoutMusic(const MusicInfo &m, MusicLayout &out) {
  out.n = 0;
  if (fontTextWidth(&Montserrat_Bold_36, m.title) <= MUSIC_MAX_W) {
    out.big = true;
    out.n = 1;
    snprintf(out.lines[0], TEXT_BUF, "%s", m.title);
  } else {
    out.big = false;
    out.n = wrapPx(&Montserrat_Bold_28, m.title, MUSIC_MAX_W, out.lines, 2);
  }
  snprintf(out.artist, TEXT_BUF, "%s", m.artist);
  if (fontTextWidth(&Montserrat_Medium_24, out.artist) > MUSIC_MAX_W) {
    ellipsize(&Montserrat_Medium_24, out.artist, MUSIC_MAX_W);
  }
}

// "m:ss", or "h:mm:ss" from an hour up.
void fmtTrackTime(char *out, size_t n, uint32_t sec) {
  if (sec >= 3600) {
    snprintf(out, n, "%u:%02u:%02u", (unsigned)(sec / 3600), (unsigned)((sec / 60) % 60),
             (unsigned)(sec % 60));
  } else {
    snprintf(out, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
  }
}
void drawMusicScreen(const GaugeFrame &f) {
  baselineTextF(&Montserrat_SemiBold_18, "NOW PLAYING", CX, CY - 165, C_TICK);
  const MusicInfo *m = f.music;
  if (m == nullptr || !m->valid) {
    baselineTextF(&Montserrat_Bold_28, "NOTHING PLAYING", CX, CY - 2, C_IDLE);
    baselineTextF(&Montserrat_Medium_24, "Start music on the phone", CX, CY + 38, C_TICK);
    return;
  }

  // Re-measure only when the track changes.
  static MusicLayout layout;
  static char seenTitle[MUSIC_TITLE_LEN + 1] = {0};
  static char seenArtist[MUSIC_ARTIST_LEN + 1] = {0};
  if (strcmp(seenTitle, m->title) != 0 || strcmp(seenArtist, m->artist) != 0) {
    layoutMusic(*m, layout);
    snprintf(seenTitle, sizeof(seenTitle), "%s", m->title);
    snprintf(seenArtist, sizeof(seenArtist), "%s", m->artist);
  }

  // Picture area at the top: the album art when the phone has sent it, otherwise a big
  // play or pause icon in a ring. Both are centred in the same square.
  const int tile = MUSIC_ART_MAX;
  const int iy = CY - 150 + tile / 2;  // centre of the square
  const uint16_t iconCol = m->playing ? C_GOOD : C_SHIFT;
  const bool hasArt = f.musicArt != nullptr && f.musicArtW > 0 && f.musicArtH > 0;
  if (hasArt) {
    const int w = f.musicArtW, h = f.musicArtH;
    cv->draw16bitRGBBitmap(CX - w / 2, iy - h / 2, (uint16_t *)f.musicArt, w, h);
    cv->drawRoundRect(CX - w / 2 - 2, iy - h / 2 - 2, w + 4, h + 4, 6, C_DIM);
    if (!m->playing) {  // paused: pause bars over the picture, on a dark disc
      cv->fillCircle(CX, iy, 30, C_BLACK);
      for (int k = 0; k < 3; k++) cv->drawCircle(CX, iy, 30 - k, iconCol);
      cv->fillRect(CX - 13, iy - 15, 9, 30, iconCol);
      cv->fillRect(CX + 4, iy - 15, 9, 30, iconCol);
    }
  } else {
    const int r = 36;
    for (int k = 0; k < 3; k++) cv->drawCircle(CX, iy, r - k, iconCol);
    if (m->playing) {
      cv->fillTriangle(CX - 10, iy - 17, CX - 10, iy + 17, CX + 19, iy, iconCol);
    } else {
      cv->fillRect(CX - 13, iy - 15, 9, 30, iconCol);
      cv->fillRect(CX + 4, iy - 15, 9, 30, iconCol);
    }
  }

  // Text, below the picture.
  const int shift = 28;
  const uint16_t titleCol = m->playing ? C_NORMAL : C_IDLE;
  int artistY;
  if (layout.big) {
    baselineTextF(&Montserrat_Bold_36, layout.lines[0], CX, CY - 2 + shift, titleCol);
    artistY = CY + 42 + shift;
  } else {
    const int firstLine = (layout.n == 1 ? CY - 5 : CY - 22) + shift;  // one line sits a little lower
    for (int i = 0; i < layout.n; i++) {
      baselineTextF(&Montserrat_Bold_28, layout.lines[i], CX, firstLine + i * 36, titleCol);
    }
    artistY = firstLine + (layout.n - 1) * 36 + 44;
  }
  if (layout.artist[0]) baselineTextF(&Montserrat_Medium_24, layout.artist, CX, artistY, C_TICK);

  // Progress bar with the time played on the left and the track length on the right.
  if (f.musicDurSec > 0) {
    const int bx = CX - 150, bw = 300, by = CY + 104;
    const uint32_t durMs = (uint32_t)f.musicDurSec * 1000UL;
    const uint32_t posMs = f.musicPosMs > durMs ? durMs : f.musicPosMs;
    const int fill = (int)((uint64_t)bw * posMs / durMs);
    cv->fillRoundRect(bx, by, bw, 8, 4, C_DIM);
    if (fill > 0) cv->fillRoundRect(bx, by, fill < 8 ? 8 : fill, 8, 4, iconCol);
    char t[12];
    fmtTrackTime(t, sizeof(t), posMs / 1000);
    baselineTextF(&Montserrat_SemiBold_18, t, bx + fontTextWidth(&Montserrat_SemiBold_18, t) / 2,
                  CY + 138, C_TICK);
    fmtTrackTime(t, sizeof(t), f.musicDurSec);
    baselineTextF(&Montserrat_SemiBold_18, t, bx + bw - fontTextWidth(&Montserrat_SemiBold_18, t) / 2,
                  CY + 138, C_TICK);
  }

  // Brief confirmation of a track-skip swipe, over the picture.
  if (f.musicFlash != nullptr) {
    const int pw = 240, ph = 54;
    cv->fillRoundRect(CX - pw / 2, iy - ph / 2, pw, ph, 27, C_BLACK);
    cv->drawRoundRect(CX - pw / 2, iy - ph / 2, pw, ph, 27, C_NORMAL);
    cv->drawRoundRect(CX - pw / 2 + 1, iy - ph / 2 + 1, pw - 2, ph - 2, 26, C_NORMAL);
    centerTextF(&Montserrat_Bold_28, f.musicFlash, CX, iy, C_NORMAL);
  }
}


// Banner over the other screens when something is wrong. Overheat flashes.
void drawEngineBanner(const GaugeFrame &f) {
  if (f.engineWarn == EngineWarn::None) return;
  const bool hot = f.engineWarn == EngineWarn::Overheat;
  if (hot && ((f.nowMs / 400) % 2) == 1) return;  // flash
  // Solid red with white text: much easier to see in sunlight than red on black.
  const int bw = 300, bh = 50;
  const int bx = CX - bw / 2, by = CY - 168;
  cv->fillRoundRect(bx, by, bw, bh, 12, C_RED);
  centerTextF(&Montserrat_Bold_28, hot ? "OVERHEATING" : "LOW VOLTAGE", CX, by + bh / 2, C_WHITE);
}

// Brightness bar: one block per level, lit up to the current one. Shown briefly after a swipe.
void drawBrightnessPopup(uint8_t level, uint8_t levels) {
  const int bw = 330, bh = 120;
  const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
  cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
  cv->drawRoundRect(bx, by, bw, bh, 18, C_NORMAL);
  cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, C_NORMAL);
  centerTextF(&Montserrat_SemiBold_18, "BRIGHTNESS", CX, by + 30, C_TICK);
  const int gap = 8, blockW = (bw - 60 - gap * (levels - 1)) / levels;
  int x = bx + 30;
  for (int i = 0; i < levels; i++) {
    const int h = 20 + i * 6;  // blocks grow taller so the direction is obvious
    const int y = by + 100 - h;
    if (i < level) cv->fillRect(x, y, blockW, h, C_NORMAL);
    else cv->drawRect(x, y, blockW, h, C_DIM);
    x += blockW + gap;
  }
}

void drawWarmedUpPopup() {
  const int bw = 330, bh = 120;
  const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
  cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
  cv->drawRoundRect(bx, by, bw, bh, 18, C_GOOD);
  cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, C_GOOD);
  centerTextF(&Montserrat_SemiBold_18, "ENGINE", CX, by + 30, C_GOOD);
  centerTextF(&Montserrat_Bold_36, "WARMED UP", CX, by + 78, C_NORMAL);
}

// ---- retro analogue rev counter --------------------------------------------------------

constexpr int R_FACE = 220;  // inside the bezel
uint32_t g_flushMs = 0;      // how long the last flush took (see gaugeLastFlushMs)

// Chrome bezel: concentric bands light-dark-light for a polished rim. When the shift
// light or an alert is on, the whole rim glows in that colour instead.
void retroBezel(bool tinted, uint16_t tint) {
  // The face is already black (fillScreen); only the rim's pixels are drawn.
  const int in = R_FACE + 1;
  if (tinted) {
    fillAnnulus(in, CX, tint);
    return;
  }
  fillAnnulus(in, CX, C_CHROME_LO);       // outer edge
  fillAnnulus(in, CX - 2, C_CHROME_MID);
  fillAnnulus(in, CX - 4, C_CHROME_HI);   // highlight
  fillAnnulus(in, CX - 7, C_CHROME_MID);
  fillAnnulus(in, CX - 10, C_CHROME_LO);  // inner edge
}

float retroAngle(float rpm) { return START_DEG + SWEEP_DEG * rpm / MAX_RPM; }

void retroDial() {
  // Red zone printed on the dial, just inside the rim.
  for (float r = REDLINE_RPM; r < MAX_RPM; r += 25) {
    quad(retroAngle(r), retroAngle(fminf(r + 30, MAX_RPM)), 202, 212, C_RED);
  }
  // Ticks every 250 rpm: long at 1000s, medium at 500s, short in between.
  for (int v = 0; v <= MAX_RPM; v += 250) {
    const float a = retroAngle(v) * DEG_TO_RAD;
    const bool major = v % 1000 == 0, half = v % 500 == 0;
    const float rIn = major ? 182 : half ? 194 : 202;
    const float w = major ? 4.5f : half ? 3.0f : 2.0f;
    const uint16_t col = v >= REDLINE_RPM ? C_RED : C_CREAM;
    thickLine(CX + cosf(a) * 212, CY + sinf(a) * 212, CX + cosf(a) * rIn, CY + sinf(a) * rIn, w, col);
  }
  // Serif numerals 0..8.
  for (int k = 0; k * 1000 <= MAX_RPM; k++) {
    const float a = retroAngle(k * 1000) * DEG_TO_RAD;
    char lbl[3];
    snprintf(lbl, sizeof(lbl), "%d", k);
    centerTextF(&FreeSerifBold18pt7b, lbl, I(CX + cosf(a) * 155), I(CY + sinf(a) * 155),
                k * 1000 >= REDLINE_RPM ? C_RED : C_CREAM);
  }
  centerTextF(&FreeSerifItalic9pt7b, "RPM", CX, CY - 78, C_CREAM);
  centerTextF(&FreeSerifItalic9pt7b, "x1000", CX, CY - 56, C_CREAM_DIM);
}

// Speed in a three-drum "odometer" window, leading zeros dimmed (e.g. 038).
void retroOdometer(float speedMph, bool live, int cx, int cy) {
  const int cellW = 40, w = cellW * 3 + 4, h = 52;  // as wide as the gap below the needle allows
  const int x0 = cx - w / 2, y0 = cy - h / 2;
  cv->fillRoundRect(x0, y0, w, h, 6, C_ODO_BG);
  cv->drawRoundRect(x0, y0, w, h, 6, C_CHROME_MID);
  cv->drawRoundRect(x0 + 1, y0 + 1, w - 2, h - 2, 5, C_CHROME_LO);
  for (int i = 1; i < 3; i++) {
    const int x = x0 + 3 + i * cellW;
    cv->drawFastVLine(x, y0 + 4, h - 8, C_CHROME_LO);
  }
  const bool have = live && speedMph >= 0;
  const int v = have ? (int)(speedMph + 0.5f) : 0;
  char d[4];
  snprintf(d, sizeof(d), "%03d", v > 999 ? 999 : v);
  for (int i = 0; i < 3; i++) {
    char c[2] = {have ? d[i] : '-', 0};
    const bool leadingZero = have && d[i] == '0' && i < 2 && (i == 0 || d[0] == '0');
    centerTextF(&FreeMonoBold24pt7b, c, x0 + 3 + i * cellW + cellW / 2, cy,
                (!have || leadingZero) ? C_CREAM_DIM : C_CREAM);
  }
}

// Tapered needle with a short counterweight tail, and a chrome hub.
void retroNeedle(float rpm) {
  const float a = retroAngle(rpm) * DEG_TO_RAD;
  const float dx = cosf(a), dy = sinf(a);  // along the needle
  const float px = -dy, py = dx;           // across it
  const float tip = 196, tail = 34;
  const float wHub = 6.5f, wTip = 1.5f, wTail = 4.5f;
  // Hub -> tip
  cv->fillTriangle(I(CX + px * wHub), I(CY + py * wHub), I(CX - px * wHub), I(CY - py * wHub),
                   I(CX + dx * tip + px * wTip), I(CY + dy * tip + py * wTip), C_NEEDLE);
  cv->fillTriangle(I(CX - px * wHub), I(CY - py * wHub), I(CX + dx * tip - px * wTip),
                   I(CY + dy * tip - py * wTip), I(CX + dx * tip + px * wTip),
                   I(CY + dy * tip + py * wTip), C_NEEDLE);
  // Hub -> tail
  cv->fillTriangle(I(CX + px * wHub), I(CY + py * wHub), I(CX - px * wHub), I(CY - py * wHub),
                   I(CX - dx * tail + px * wTail), I(CY - dy * tail + py * wTail), C_NEEDLE);
  cv->fillTriangle(I(CX - px * wHub), I(CY - py * wHub), I(CX - dx * tail - px * wTail),
                   I(CY - dy * tail - py * wTail), I(CX - dx * tail + px * wTail),
                   I(CY - dy * tail + py * wTail), C_NEEDLE);
  cv->fillCircle(CX, CY, 16, C_CHROME_MID);
  cv->fillCircle(CX, CY, 12, C_CHROME_HI);
  cv->fillCircle(CX, CY, 6, C_CHROME_LO);
}

// The parts of the retro face that never change: bezel, red zone, ticks, numerals and labels.
void retroStaticFace() {
  cv->fillScreen(C_BLACK);
  retroBezel(false, 0);
  retroDial();
  centerTextF(&FreeSerifItalic9pt7b, "MPH", CX, CY + 128, C_CREAM_DIM);
}

// The static face is drawn once into a spare PSRAM buffer, then copied over the frame buffer
// each frame. That replaces clearing the screen and redrawing hundreds of shapes and glyphs.
uint16_t *g_retroBase = nullptr;
bool g_retroBaseValid = false;

// Partial updates. After a retro frame the frame buffer equals the cached face everywhere
// except the tiles drawn on that frame (g_prevDirty). So the next retro frame only has to put
// those tiles back, and only the tiles it puts back or draws on need sending to the panel.
TrackedCanvas::Tiles g_prevDirty = {};
TrackedCanvas::Tiles g_restored = {};
bool g_prevWasRetro = false;  // the last frame was a retro frame, sent completely
bool g_sendAll = true;        // this frame must be sent in full

void retroBackground() {
  const size_t bytes = (size_t)LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t);
  uint16_t *fb = cv->getFramebuffer();
  g_sendAll = true;
  if (g_retroBase == nullptr && fb != nullptr) g_retroBase = (uint16_t *)ps_malloc(bytes);
  if (g_retroBase == nullptr || fb == nullptr) {  // no spare buffer: draw it the slow way
    retroStaticFace();
    return;
  }
  if (!g_retroBaseValid) {
    retroStaticFace();  // the frame buffer now holds the face
    memcpy(g_retroBase, fb, bytes);
    g_retroBaseValid = true;
    return;
  }
  if (g_prevWasRetro) {
    cv->restoreTiles(g_retroBase, g_prevDirty);
    memcpy(g_restored, g_prevDirty, sizeof(g_restored));
    g_sendAll = false;
  } else {
    memcpy(fb, g_retroBase, bytes);
  }
}

void drawRetro(const GaugeFrame &f, float rpm, bool live, bool ringOn, uint16_t ringCol) {
  retroBackground();
  if (ringOn) retroBezel(true, ringCol);  // shift light or alert: the whole rim glows

  // Everything below the hub sits in the open gap at the bottom of the dial, where the
  // needle never goes (0 rpm is at 135 degrees, 8000 at 45).
  retroOdometer(f.speedMph, live, CX, CY + 88);

  if (live && f.gear > 0) {
    cv->fillCircle(CX, CY + 163, 21, C_ODO_BG);
    cv->drawCircle(CX, CY + 163, 21, C_CHROME_MID);
    cv->drawCircle(CX, CY + 163, 20, C_CHROME_LO);
    char g[3];
    snprintf(g, sizeof(g), "%u", (unsigned)f.gear);
    centerTextF(&FreeSerifBold12pt7b, g, CX, CY + 163, C_CREAM);
  } else if (!live) {
    drawStatusRetro(f.state, CY + 163);
  }
  if (f.clockText != nullptr) {
    centerTextF(&FreeMonoBold9pt7b, f.clockText, CX, CY + 199, C_CREAM_DIM);
  }

  retroNeedle(rpm);  // last, so it sweeps over the markings
}

}  // namespace

void gaugeSetBrightness(uint8_t value) { panel->setBrightness(value); }

bool gaugeBegin() {
  if (!panel->begin()) return false;
  if (!cv->begin(GFX_SKIP_OUTPUT_BEGIN)) return false;  // panel already started
  panel->setBrightness(BRIGHTNESS);
  cv->fillScreen(C_BLACK);
  cv->flush();
  return true;
}

void gaugeSetLightMode(bool light) { setTheme(light); }

void gaugeDraw(const GaugeFrame &f) {
  // The retro dial is always dark (black face, cream markings), even in light mode.
  const bool lightMode = g_light;
  if (lightMode && f.screen == GaugeScreen::Retro) setTheme(false);

  const uint16_t alertCol = (f.alertType == ALERT_CALL) ? C_CALL : C_ALERT;
  const bool live = (f.state == GaugeState::Live || f.state == GaugeState::Demo);
  float rpm = live ? f.rpm : 0;
  if (rpm < 0) rpm = 0;
  if (rpm > MAX_RPM) rpm = MAX_RPM;

  cv->clearDirty();
  if (f.screen != GaugeScreen::Retro) cv->fillScreen(C_BLACK);  // retro starts from its cached face
  // Edge rings are drawn first (as a filled disc then a black inner disc), so all
  // other content goes on top. On the retro screen the chrome bezel lights up instead.
  uint16_t ringCol = 0;
  const bool ringOn = ringState(f, rpm, live, alertCol, ringCol);
  if (ringOn && f.screen != GaugeScreen::Retro) ring(ringCol);

  char num[8];
  int shownRpm = ((int)(rpm + 5) / 10) * 10;

  switch (f.screen) {
    case GaugeScreen::SpeedAndRevs: {
      drawArc(rpm, live);
      // Small RPM readout above, big speed in the middle.
      if (live) snprintf(num, sizeof(num), "%d", shownRpm);
      else snprintf(num, sizeof(num), "---");
      centerTextF(&Montserrat_NumBold_40, num, CX, CY - 85, colorForRpm(rpm, live));
      centerTextF(&Montserrat_SemiBold_18, "RPM", CX, CY - 50, C_TICK);
      speedText(num, sizeof(num), f.speedMph, live);
      centerTextF(&Montserrat_NumBold_100, num, CX, CY + 20, live ? C_NORMAL : C_IDLE);
      centerTextF(&Montserrat_Medium_24, "MPH", CX, CY + 90, C_TICK);
      if (live) drawGear(f.gear, CX + 98, CY + 20, 6);  // right of the speed, clear of the arc's "7"
      drawStatus(f.state, CY + 125);
      break;
    }
    case GaugeScreen::RevsOnly: {
      drawArc(rpm, live);
      if (live) snprintf(num, sizeof(num), "%d", shownRpm);
      else snprintf(num, sizeof(num), "---");
      centerTextF(&Montserrat_NumBold_80, num, CX, CY - 5, colorForRpm(rpm, live));
      centerTextF(&Montserrat_Medium_24, "RPM", CX, CY + 60, C_TICK);
      if (live) drawGear(f.gear, CX, CY + 118, 6);  // under RPM
      drawStatus(f.state, CY + 115);
      break;
    }
    case GaugeScreen::SpeedOnly: {
      speedText(num, sizeof(num), f.speedMph, live);
      centerTextF(&Montserrat_NumBold_150, num, CX, CY - 20, live ? C_NORMAL : C_IDLE);
      centerTextF(&Montserrat_Bold_28, "MPH", CX, CY + 85, C_TICK);
      if (live) drawGear(f.gear, CX, CY + 130, 4);  // under MPH
      drawStatus(f.state, CY + 150);
      break;
    }
    case GaugeScreen::Retro:
      drawRetro(f, rpm, live, ringOn, ringCol);
      break;
    case GaugeScreen::Trip:
      drawTripScreen(f);
      break;
    case GaugeScreen::Engine:
      drawEngineScreen(f);
      break;
    case GaugeScreen::Battery:
      drawBatteryScreen(f);
      break;
    case GaugeScreen::Music:
      drawMusicScreen(f);
      break;
    case GaugeScreen::Weather:
      drawWeatherScreen(f);
      break;
    case GaugeScreen::Nav:
      drawNavScreen(f, live);
      break;
    default:
      break;
  }

  // Clock in the open gap at the bottom, below the ends of the arc (retro draws its own).
  if (f.clockText != nullptr && f.screen != GaugeScreen::Retro) {
    centerTextF(&Montserrat_NumMedium_30, f.clockText, CX, CY + 180, C_TICK);
  }

  // Engine warning banner (the Engine screen shows warnings itself).
  if (f.screen != GaugeScreen::Engine) drawEngineBanner(f);

  // Pop-ups over the middle of the screen. A message or call wins over a turn.
  if (f.alertText != nullptr) {
    const int bw = 330, bh = 120;
    const int bx = CX - bw / 2, by = CY - bh / 2 + 5;
    cv->fillRoundRect(bx, by, bw, bh, 18, C_BLACK);
    cv->drawRoundRect(bx, by, bw, bh, 18, alertCol);
    cv->drawRoundRect(bx + 1, by + 1, bw - 2, bh - 2, 17, alertCol);
    centerTextF(&Montserrat_SemiBold_18, alertTitle(f.alertType), CX, by + 30, alertCol);
    centerTextF(&Montserrat_Bold_36, f.alertText, CX, by + 78, C_NORMAL);
  } else if (f.navPopup && f.nav != nullptr && f.screen != GaugeScreen::Nav) {
    drawNavPopup(f, *f.nav);
  } else if (f.warmedUp && f.screen != GaugeScreen::Engine) {
    drawWarmedUpPopup();
  }
  // The brightness bar goes on top of everything while it is showing.
  if (f.brightLevel > 0) drawBrightnessPopup(f.brightLevel, f.brightLevels);

  const uint32_t flushStart = millis();
  const bool retro = f.screen == GaugeScreen::Retro;
  bool sent = false;
  if (retro && !g_sendAll) {
    // Send what was put back and what was drawn on.
    TrackedCanvas::Tiles send;
    for (int ty = 0; ty < TrackedCanvas::TY; ty++)
      for (int tx = 0; tx < TrackedCanvas::TX; tx++)
        send[ty][tx] = cv->dirty[ty][tx] | g_restored[ty][tx];
    sent = cv->flushTiles(send);
  }
  if (!sent) cv->flush();
  // Remember what differs from the cached face, for the next retro frame.
  g_prevWasRetro = retro && g_retroBaseValid && (sent || g_sendAll);
  if (retro) memcpy(g_prevDirty, cv->dirty, sizeof(g_prevDirty));
  g_flushMs = millis() - flushStart;
  if (lightMode && f.screen == GaugeScreen::Retro) setTheme(true);
}

uint32_t gaugeLastFlushMs() { return g_flushMs; }

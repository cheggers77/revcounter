#include "touch.h"

#include <Wire.h>

#include "TouchDrvCSTXXX.hpp"
#include "config.h"
#include "pin_config.h"

namespace {

TouchDrvCST92xx g_touch;
bool g_ok = false;

volatile bool g_irq = false;
void IRAM_ATTR onTouchIrq() { g_irq = true; }

// Finger tracking for tap detection.
bool g_down = false;
uint32_t g_downAt = 0;       // when the finger first touched
uint32_t g_lastSeenAt = 0;   // last time a touch point was reported
uint32_t g_lastPollAt = 0;
uint32_t g_lastEventAt = 0;
int16_t g_x0 = 0, g_y0 = 0;  // where it touched
int16_t g_x = 0, g_y = 0;    // latest position

// Maps the controller's raw coordinates to screen x (left to right) and y (top to bottom).
void mapPoint(int16_t rx, int16_t ry, int16_t &x, int16_t &y) {
#if TOUCH_SWAP_XY
  x = ry;
  y = rx;
#else
  x = rx;
  y = ry;
#endif
#if TOUCH_FLIP_X
  x = (LCD_WIDTH - 1) - x;
#endif
#if TOUCH_FLIP_Y
  y = (LCD_HEIGHT - 1) - y;
#endif
}

}  // namespace

namespace Touch {

bool begin() {
  g_touch.setPins(TP_RESET, TP_INT);
  // sda/scl are -1: the bus is already running (Clock::begin), do not restart it.
  if (!g_touch.begin(Wire, CST92XX_SLAVE_ADDRESS, -1, -1)) {
    Serial.println("Touch: CST9217 did not answer, using the BOOT button only");
    return false;
  }
  pinMode(TP_INT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchIrq, FALLING);
  g_ok = true;
  Serial.println("Touch: ready (tap right/left half = next/previous screen, swipe up/down = brightness, hold = dark/light)");
  return true;
}

Event poll(uint32_t now) {
  if (!g_ok) return Event::None;

  // Idle: only talk to the controller when it signals a touch. While a finger is down,
  // poll every 20 ms so the release is noticed.
  const bool irq = g_irq;
  g_irq = false;
  if (!irq && !g_down) return Event::None;
  if (g_down && now - g_lastPollAt < 20) return Event::None;
  g_lastPollAt = now;

  int16_t px[1] = {0}, py[1] = {0};
  const uint8_t n = g_touch.getPoint(px, py, 1);

  if (n > 0) {
    g_lastSeenAt = now;
    mapPoint(px[0], py[0], g_x, g_y);
    if (!g_down) {
      g_down = true;
      g_downAt = now;
      g_x0 = g_x;
      g_y0 = g_y;
    }
    return Event::None;
  }

  // No point reported. Count it as released after a short gap (the controller can drop a
  // report or two mid-touch).
  if (g_down && now - g_lastSeenAt >= 60) {
    g_down = false;
    const uint32_t held = g_lastSeenAt - g_downAt;
    const int dx = abs((int)g_x - (int)g_x0), dy = abs((int)g_y - (int)g_y0);
    const bool isTap = held <= TOUCH_TAP_MAX_MS && dx <= TOUCH_TAP_SLOP && dy <= TOUCH_TAP_SLOP;
    // A swipe is mostly vertical: far enough, and at least twice as far up/down as sideways.
    const bool isSwipe = held <= TOUCH_SWIPE_MAX_MS && dy >= TOUCH_SWIPE_MIN && dy >= 2 * dx;
    // A sideways swipe: further than a vertical one (gloves), and at least twice as far
    // sideways as up/down.
    const bool isHSwipe = held <= TOUCH_SWIPE_MAX_MS && dx >= TOUCH_HSWIPE_MIN && dx >= 2 * dy;
    const bool isLong = held >= TOUCH_LONG_MS && dx <= TOUCH_TAP_SLOP && dy <= TOUCH_TAP_SLOP;
    if (now - g_lastEventAt < TOUCH_DEBOUNCE_MS) return Event::None;
    if (isLong) {
      g_lastEventAt = now;
      Serial.println("Touch: long press, switching dark / light mode");
      return Event::ToggleTheme;
    }
    if (isTap) {
      g_lastEventAt = now;
      Serial.printf("Touch: tap at x=%d y=%d\n", g_x0, g_y0);
      return g_x0 >= LCD_WIDTH / 2 ? Event::Next : Event::Prev;
    }
    if (isHSwipe) {
      g_lastEventAt = now;
      const bool left = g_x < g_x0;  // finger moved towards the left of the screen
      Serial.printf("Touch: swipe %s (dx=%d)\n", left ? "left" : "right", (int)(g_x - g_x0));
      return left ? Event::SwipeLeft : Event::SwipeRight;
    }
    if (isSwipe) {
      g_lastEventAt = now;
      const bool up = g_y < g_y0;  // finger moved towards the top of the screen
      Serial.printf("Touch: swipe %s (dy=%d)\n", up ? "up" : "down", (int)(g_y - g_y0));
      return up ? Event::BrightUp : Event::BrightDown;
    }
  }
  return Event::None;
}

}  // namespace Touch

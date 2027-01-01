#include "rpm_link.h"

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

#include "config.h"

namespace {
volatile bool g_connected = false;
volatile uint16_t g_rpm = 0;
volatile uint32_t g_lastMs = 0;
volatile int g_speedKmh = -1;
volatile uint8_t g_gear = 0;
volatile uint32_t g_timeEpoch = 0;
volatile uint32_t g_timeRxMs = 0;
volatile uint32_t g_timeSeq = 0;

// Alert text (e.g. WhatsApp sender). Written by the BLE task, read by loop().
portMUX_TYPE g_alertMux = portMUX_INITIALIZER_UNLOCKED;
char g_alert[ALERT_MAX_LEN + 1] = {0};
char g_alertType = 0;
uint32_t g_alertSeq = 0;

// Latest navigation instruction. Written by the BLE task, read by loop().
portMUX_TYPE g_navMux = portMUX_INITIALIZER_UNLOCKED;
NavInfo g_nav;
uint32_t g_navSeq = 0;

// Latest weather (same lock as nav: both are small, rare messages).
WeatherInfo g_weather;
uint32_t g_weatherSeq = 0;

TripInfo g_trip;
uint32_t g_tripSeq = 0;

EngineInfo g_engine;
uint32_t g_engineSeq = 0;

MusicInfo g_music;
uint32_t g_musicSeq = 0;

BLECharacteristic *g_cmdChar = nullptr;  // notify characteristic: commands to the phone

MusicTime g_musicTime;
uint32_t g_musicTimeSeq = 0;

// A picture sent from the phone in pieces (album art, Google's turn arrow). Two buffers: a
// new image is received into the one that is not on show, so the picture being drawn is
// never overwritten part way. Written by the BLE task, read by loop().
struct ImageSlot {
  const uint8_t maxSide;        // largest width / height accepted
  const uint8_t bytesPerPixel;  // 2 = RGB565, 1 = 8-bit mask
  uint8_t *buf[2] = {nullptr, nullptr};
  int lastIdx = -1;  // buffer that last held a complete image
  int rxIdx = 0;     // buffer being filled
  bool rxOk = false;
  uint8_t rxW = 0, rxH = 0;
  uint16_t rxId = 0;
  uint32_t rxExpect = 0, rxGot = 0;
  const uint8_t *volatile shown = nullptr;  // complete image on show, or nullptr
  volatile uint8_t w = 0, h = 0;
  volatile uint32_t seq = 0;  // goes up each time a new complete image is shown

  ImageSlot(uint8_t side, uint8_t bpp) : maxSide(side), bytesPerPixel(bpp) {}
};

ImageSlot g_art(MUSIC_ART_MAX, 2);     // album art, RGB565
ImageSlot g_navIcon(NAV_ICON_MAX, 1);  // Google Maps' turn arrow, 8-bit mask

// Handles an image message for slot s (bytes 0-1 already checked). See rpm_link.h.
template <typename T>
void handleImage(ImageSlot &s, const T &v) {
  const size_t len = v.length();
  if (len < 3) return;
  switch ((uint8_t)v[2]) {
    case 0: {  // begin
      s.shown = nullptr;
      s.rxOk = false;
      if (len < 7) return;
      const uint8_t w = (uint8_t)v[3], h = (uint8_t)v[4];
      if (w == 0 || h == 0 || w > s.maxSide || h > s.maxSide) return;
      const size_t bytes = (size_t)s.maxSide * s.maxSide * s.bytesPerPixel;
      for (int i = 0; i < 2; i++) {
        if (s.buf[i] == nullptr) s.buf[i] = (uint8_t *)ps_malloc(bytes);
        if (s.buf[i] == nullptr) return;  // no memory: no picture
      }
      s.rxIdx = (s.lastIdx == 0) ? 1 : 0;
      s.rxW = w;
      s.rxH = h;
      s.rxId = (uint16_t)((uint8_t)v[5] | ((uint8_t)v[6] << 8));
      s.rxExpect = (uint32_t)w * h * s.bytesPerPixel;
      s.rxGot = 0;
      s.rxOk = true;
      break;
    }
    case 1: {  // data
      if (!s.rxOk || len < 5) return;
      const uint32_t off = (uint32_t)((uint8_t)v[3] | ((uint8_t)v[4] << 8));
      const uint32_t n = (uint32_t)(len - 5);
      if (off != s.rxGot || off + n > s.rxExpect) {
        s.rxOk = false;  // a gap or too much data: drop this image
        return;
      }
      uint8_t *dst = s.buf[s.rxIdx] + off;
      for (uint32_t i = 0; i < n; i++) dst[i] = (uint8_t)v[5 + i];
      s.rxGot += n;
      break;
    }
    case 2: {  // end
      if (!s.rxOk || len < 5) return;
      const uint16_t id = (uint16_t)((uint8_t)v[3] | ((uint8_t)v[4] << 8));
      if (id == s.rxId && s.rxGot == s.rxExpect) {
        s.lastIdx = s.rxIdx;
        s.w = s.rxW;  // size first, then the pointer that makes the image visible
        s.h = s.rxH;
        s.seq = s.seq + 1;
        s.shown = s.buf[s.rxIdx];
      }
      s.rxOk = false;
      break;
    }
    default:  // clear
      s.shown = nullptr;
      s.rxOk = false;
      break;
  }
}

// Copies up to maxLen printable ASCII bytes from v[start..] into out (NUL-terminated).
// Stops at the first NUL (fields are NUL-padded).
template <typename T>
void copyAscii(const T &v, size_t start, size_t maxLen, char *out) {
  size_t n = 0;
  for (size_t i = start; i < v.length() && i < start + maxLen; i++) {
    char ch = (char)v[i];
    if (ch == 0) break;
    if (ch >= 0x20 && ch <= 0x7E) out[n++] = ch;
  }
  out[n] = 0;
}

class ServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { g_connected = true; }
  void onDisconnect(BLEServer *) override {
    g_connected = false;
    BLEDevice::startAdvertising();  // let the phone reconnect
  }
};

class RpmCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    // getValue() is std::string on Arduino-ESP32 2.x and String on 3.x;
    // length() and operator[] work for both.
    auto v = c->getValue();
    const uint32_t now = millis();

    // Album art message: bytes 0-1 = 0xFFF8 marker (see rpm_link.h).
    if (v.length() >= 3 && (uint8_t)v[0] == 0xF8 && (uint8_t)v[1] == 0xFF) {
      handleImage(g_art, v);
      return;
    }

    // Turn arrow message: bytes 0-1 = 0xFFF7 marker, same layout as album art.
    if (v.length() >= 3 && (uint8_t)v[0] == 0xF7 && (uint8_t)v[1] == 0xFF) {
      handleImage(g_navIcon, v);
      return;
    }

    // Music time message: bytes 0-1 = 0xFFF9 marker (see rpm_link.h).
    if (v.length() >= 8 && (uint8_t)v[0] == 0xF9 && (uint8_t)v[1] == 0xFF) {
      MusicTime t;
      t.durationSec = (uint16_t)((uint8_t)v[2] | ((uint8_t)v[3] << 8));
      t.posSec = (uint16_t)((uint8_t)v[4] | ((uint8_t)v[5] << 8));
      t.playing = ((uint8_t)v[6] & 1) != 0;
      t.valid = (((uint8_t)v[6] & 2) != 0) && t.durationSec > 0;
      portENTER_CRITICAL(&g_navMux);
      g_musicTime = t;
      g_musicTimeSeq++;
      portEXIT_CRITICAL(&g_navMux);
      return;
    }

    // Music message: bytes 0-1 = 0xFFFA marker (see rpm_link.h).
    if (v.length() >= 3 && (uint8_t)v[0] == 0xFA && (uint8_t)v[1] == 0xFF) {
      MusicInfo m;
      const uint8_t flags = (uint8_t)v[2];
      m.playing = (flags & 1) != 0;
      m.valid = (flags & 2) != 0;
      size_t i = 3, n = 0;
      for (; i < v.length() && (uint8_t)v[i] != 0; i++) {  // title, up to the 0 byte
        const char ch = (char)v[i];
        if (ch >= 0x20 && ch <= 0x7E && n < MUSIC_TITLE_LEN) m.title[n++] = ch;
      }
      m.title[n] = 0;
      n = 0;
      for (i++; i < v.length(); i++) {  // artist, after the 0 byte
        const char ch = (char)v[i];
        if (ch >= 0x20 && ch <= 0x7E && n < MUSIC_ARTIST_LEN) m.artist[n++] = ch;
      }
      m.artist[n] = 0;
      if (m.title[0] == 0) m.valid = false;
      portENTER_CRITICAL(&g_navMux);
      g_music = m;
      g_musicSeq++;
      portEXIT_CRITICAL(&g_navMux);
      return;
    }

    // Engine message: bytes 0-1 = 0xFFFB marker (see rpm_link.h).
    if (v.length() >= 6 && (uint8_t)v[0] == 0xFB && (uint8_t)v[1] == 0xFF) {
      EngineInfo e;
      e.coolantValid = ((uint8_t)v[2] & 1) != 0;
      e.voltsValid = ((uint8_t)v[2] & 2) != 0;
      e.coolantC = (int16_t)(uint8_t)v[3] - 40;
      e.decivolts = (uint16_t)((uint8_t)v[4] | ((uint8_t)v[5] << 8));
      portENTER_CRITICAL(&g_navMux);
      g_engine = e;
      g_engineSeq++;
      portEXIT_CRITICAL(&g_navMux);
      return;
    }

    // Trip message: bytes 0-1 = 0xFFFC marker (see rpm_link.h).
    if (v.length() >= 11 && (uint8_t)v[0] == 0xFC && (uint8_t)v[1] == 0xFF) {
      TripInfo t;
      t.centiMiles = (uint32_t)(uint8_t)v[2] | ((uint32_t)(uint8_t)v[3] << 8) |
                     ((uint32_t)(uint8_t)v[4] << 16);
      t.rideMin = (uint16_t)((uint8_t)v[5] | ((uint8_t)v[6] << 8));
      t.movingMin = (uint16_t)((uint8_t)v[7] | ((uint8_t)v[8] << 8));
      t.maxMph = (uint8_t)v[9];
      t.started = ((uint8_t)v[10] & 1) != 0;
      portENTER_CRITICAL(&g_navMux);
      g_trip = t;
      g_tripSeq++;
      portEXIT_CRITICAL(&g_navMux);
      return;
    }

    // Weather message: bytes 0-1 = 0xFFFD marker (see rpm_link.h).
    if (v.length() >= 14 && (uint8_t)v[0] == 0xFD && (uint8_t)v[1] == 0xFF) {
      WeatherInfo w;
      w.code = (uint8_t)v[2];
      w.isDay = ((uint8_t)v[3] & 1) != 0;
      w.valid = ((uint8_t)v[3] & 2) != 0;
      w.tempC = (int8_t)v[4];
      w.feelsC = (int8_t)v[5];
      w.windMph = (uint8_t)v[6];
      w.gustMph = (uint8_t)v[7];
      w.rainInMin = (uint8_t)v[8];
      w.rainProb1h = (uint8_t)v[9];
      w.rainProb3h = (uint8_t)v[10];
      w.highC = (int8_t)v[11];
      w.lowC = (int8_t)v[12];
      w.ageMin = (uint8_t)v[13];
      portENTER_CRITICAL(&g_navMux);
      g_weather = w;
      g_weatherSeq++;
      portEXIT_CRITICAL(&g_navMux);
      return;
    }

    // Navigation message: bytes 0-1 = 0xFFFE marker (see rpm_link.h).
    if (v.length() >= 6 && (uint8_t)v[0] == 0xFE && (uint8_t)v[1] == 0xFF) {
      NavInfo n;
      n.maneuver = (uint8_t)v[2];
      n.exitNum = (uint8_t)v[3];
      n.metres = (uint16_t)((uint8_t)v[4] | ((uint8_t)v[5] << 8));
      copyAscii(v, 6, NAV_DIST_LEN, n.dist);
      copyAscii(v, 6 + NAV_DIST_LEN, NAV_ROAD_LEN, n.road);
      // Trip line (optional): after the road, behind a 0 byte.
      size_t z = 6 + NAV_DIST_LEN;
      while (z < v.length() && (uint8_t)v[z] != 0) z++;
      if (z < v.length()) copyAscii(v, z + 1, NAV_TRIP_LEN, n.trip);
      portENTER_CRITICAL(&g_navMux);
      g_nav = n;
      g_navSeq++;
      portEXIT_CRITICAL(&g_navMux);
      return;
    }

    if (v.length() >= 8) {
      g_timeEpoch = (uint32_t)(uint8_t)v[4] | ((uint32_t)(uint8_t)v[5] << 8) |
                    ((uint32_t)(uint8_t)v[6] << 16) | ((uint32_t)(uint8_t)v[7] << 24);
      g_timeRxMs = now;
      g_timeSeq = g_timeSeq + 1;  // published last, so main loop sees epoch/rxMs first
    }
    if (v.length() > 8) {
      // Byte 8 = alert type, bytes 9.. = name. Keep printable ASCII only (built-in font).
      const char type = (char)v[8];
      char tmp[ALERT_MAX_LEN + 1];
      size_t n = 0;
      for (size_t i = 9; i < v.length() && n < ALERT_MAX_LEN; i++) {
        char ch = (char)v[i];
        if (ch >= 0x20 && ch <= 0x7E) tmp[n++] = ch;
      }
      tmp[n] = 0;
      const bool known = type == ALERT_MESSAGE || type == ALERT_CALL ||
                         type == ALERT_WA_CALL || type == ALERT_CLEAR;
      if (known && (n > 0 || type == ALERT_CLEAR)) {
        portENTER_CRITICAL(&g_alertMux);
        memcpy(g_alert, tmp, n + 1);
        g_alertType = type;
        g_alertSeq++;
        portEXIT_CRITICAL(&g_alertMux);
      }
    }
    if (v.length() >= 2) {
      uint16_t r = (uint16_t)((uint8_t)v[0] | ((uint8_t)v[1] << 8));
      if (r == 0xFFFF) return;  // time-only message: no bike data
      g_rpm = r;
      if (v.length() >= 4) {
        uint16_t s = (uint16_t)((uint8_t)v[2] | ((uint8_t)v[3] << 8));
        if (s == 0xFFFF) {
          g_speedKmh = -1;
          g_gear = 0;
        } else {
          g_speedKmh = (int)(s & 0x0FFF);  // bits 0-11 km/h
          g_gear = (uint8_t)(s >> 12);     // bits 12-15 gear, 0 = unknown
        }
      } else {
        g_speedKmh = -1;
        g_gear = 0;
      }
      g_lastMs = now;
    }
  }
};
}  // namespace

namespace RpmLink {

void begin() {
  BLEDevice::init(BLE_DEVICE_NAME);
  // Allow bigger writes (nav messages are ~38 bytes). The phone requests the MTU;
  // this sets the most we will accept.
  BLEDevice::setMTU(BLE_MTU);
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCb());

  BLEService *svc = server->createService(RPM_SERVICE_UUID);
  BLECharacteristic *ch = svc->createCharacteristic(
      RPM_CHAR_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  ch->setCallbacks(new RpmCb());
  // Commands to the phone. NimBLE adds the descriptor the phone subscribes with by itself.
  g_cmdChar = svc->createCharacteristic(CMD_CHAR_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  svc->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(RPM_SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}

bool sendCommand(uint8_t cmd) {
  if (!g_connected || g_cmdChar == nullptr) return false;
  g_cmdChar->setValue(&cmd, 1);
  g_cmdChar->notify();
  return true;
}

bool clientConnected() { return g_connected; }
uint16_t rpm() { return g_rpm; }
int speedKmh() { return g_speedKmh; }
uint8_t gear() { return g_gear; }
uint32_t lastUpdateMs() { return g_lastMs; }

bool takeTrip(TripInfo &out) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_navMux);
  if (g_tripSeq != seen) {
    seen = g_tripSeq;
    out = g_trip;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_navMux);
  return fresh;
}

bool takeMusic(MusicInfo &out) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_navMux);
  if (g_musicSeq != seen) {
    seen = g_musicSeq;
    out = g_music;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_navMux);
  return fresh;
}

bool takeMusicTime(MusicTime &out) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_navMux);
  if (g_musicTimeSeq != seen) {
    seen = g_musicTimeSeq;
    out = g_musicTime;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_navMux);
  return fresh;
}

const uint16_t *musicArt(uint8_t &w, uint8_t &h) {
  const uint8_t *p = g_art.shown;
  w = g_art.w;
  h = g_art.h;
  return (const uint16_t *)p;
}

const uint8_t *navIcon(uint8_t &w, uint8_t &h, uint32_t &seq) {
  const uint8_t *p = g_navIcon.shown;
  w = g_navIcon.w;
  h = g_navIcon.h;
  seq = g_navIcon.seq;
  return p;
}

bool takeEngine(EngineInfo &out) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_navMux);
  if (g_engineSeq != seen) {
    seen = g_engineSeq;
    out = g_engine;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_navMux);
  return fresh;
}

bool takeWeather(WeatherInfo &out) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_navMux);
  if (g_weatherSeq != seen) {
    seen = g_weatherSeq;
    out = g_weather;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_navMux);
  return fresh;
}

bool takeNav(NavInfo &out) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_navMux);
  if (g_navSeq != seen) {
    seen = g_navSeq;
    out = g_nav;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_navMux);
  return fresh;
}

bool takeAlert(char &type, char *buf, size_t n) {
  static uint32_t seen = 0;
  bool fresh = false;
  portENTER_CRITICAL(&g_alertMux);
  if (g_alertSeq != seen) {
    seen = g_alertSeq;
    type = g_alertType;
    strncpy(buf, g_alert, n - 1);
    buf[n - 1] = 0;
    fresh = true;
  }
  portEXIT_CRITICAL(&g_alertMux);
  return fresh;
}

bool takeTime(uint32_t &epoch, uint32_t &rxMs) {
  static uint32_t seen = 0;
  uint32_t seq = g_timeSeq;
  if (seq == seen) return false;
  seen = seq;
  epoch = g_timeEpoch;
  rxMs = g_timeRxMs;
  return true;
}

}  // namespace RpmLink

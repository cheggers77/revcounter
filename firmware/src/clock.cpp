#include "clock.h"

#include <Wire.h>

#include "pin_config.h"

namespace {

constexpr uint8_t RTC_ADDR = 0x51;      // PCF85063
constexpr uint8_t REG_SECONDS = 0x04;   // seconds..years are 0x04..0x0A
constexpr uint32_t RTC_WRITE_EVERY_MS = 10UL * 60UL * 1000UL;

bool g_valid = false;
uint32_t g_baseEpoch = 0;   // local time (seconds) at g_baseMs
uint32_t g_baseMs = 0;
uint32_t g_lastRtcWrite = 0;
bool g_rtcWritten = false;

uint8_t toBcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
int fromBcd(uint8_t b) { return (b >> 4) * 10 + (b & 0x0F); }

// Days since 1970-01-01 <-> civil date (proleptic Gregorian), after H. Hinnant.
int32_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}

void civilFromDays(int32_t z, int &y, int &m, int &d) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y += (m <= 2);
}

uint32_t nowEpoch() { return g_baseEpoch + (millis() - g_baseMs) / 1000; }

bool rtcRead(uint32_t &epoch) {
  Wire.beginTransmission(RTC_ADDR);
  Wire.write(REG_SECONDS);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)RTC_ADDR, 7) != 7) return false;
  uint8_t r[7];
  for (int i = 0; i < 7; i++) r[i] = Wire.read();
  if (r[0] & 0x80) return false;  // OS flag: oscillator stopped, time not trustworthy
  int sec = fromBcd(r[0] & 0x7F);
  int min = fromBcd(r[1] & 0x7F);
  int hour = fromBcd(r[2] & 0x3F);  // 24 h mode (Control_1 12_24 bit = 0, the default)
  int day = fromBcd(r[3] & 0x3F);
  int month = fromBcd(r[5] & 0x1F);
  int year = 2000 + fromBcd(r[6]);
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || min > 59 || sec > 59 ||
      year < 2024) {
    return false;
  }
  epoch = (uint32_t)daysFromCivil(year, month, day) * 86400UL + hour * 3600UL + min * 60UL + sec;
  return true;
}

void rtcWrite(uint32_t epoch) {
  int32_t days = (int32_t)(epoch / 86400UL);
  uint32_t rem = epoch % 86400UL;
  int y, m, d;
  civilFromDays(days, y, m, d);
  int weekday = (int)((days + 4) % 7);  // 1970-01-01 was a Thursday (4); 0 = Sunday
  Wire.beginTransmission(RTC_ADDR);
  Wire.write(REG_SECONDS);
  Wire.write(toBcd(rem % 60));          // writing seconds also clears the OS flag
  Wire.write(toBcd((rem / 60) % 60));
  Wire.write(toBcd(rem / 3600));
  Wire.write(toBcd(d));
  Wire.write((uint8_t)weekday);
  Wire.write(toBcd(m));
  Wire.write(toBcd(y % 100));
  Wire.endTransmission();
}

}  // namespace

namespace Clock {

void begin() {
  Wire.begin(IIC_SDA, IIC_SCL);
  uint32_t e;
  if (rtcRead(e)) {
    g_baseEpoch = e;
    g_baseMs = millis();
    g_valid = true;
  }
}

void sync(uint32_t localEpoch, uint32_t rxMs) {
  g_baseEpoch = localEpoch;
  g_baseMs = rxMs;
  g_valid = true;
  // Persist on the first sync after boot, then occasionally to correct RTC drift.
  uint32_t now = millis();
  if (!g_rtcWritten || now - g_lastRtcWrite >= RTC_WRITE_EVERY_MS) {
    rtcWrite(nowEpoch());
    g_rtcWritten = true;
    g_lastRtcWrite = now;
  }
}

bool valid() { return g_valid; }

bool format(char *buf, size_t n) {
  if (!g_valid) return false;
  uint32_t secOfDay = nowEpoch() % 86400UL;
  snprintf(buf, n, "%02u:%02u", (unsigned)(secOfDay / 3600), (unsigned)((secOfDay / 60) % 60));
  return true;
}

}  // namespace Clock

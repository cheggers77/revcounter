#pragma once
#include <Arduino.h>

#include "engine.h"
#include "music.h"
#include "nav.h"
#include "trip.h"
#include "weather.h"

// BLE peripheral that receives data from the phone. All values little-endian.
//
// Data message:
//   bytes 0-1  RPM (uint16). 0xFFFF = no bike data in this message (time only).
//   bytes 2-3  speed (uint16): bits 0-11 km/h, bits 12-15 gear (0 = unknown).
//              0xFFFF = no speed.                                   [optional]
//   bytes 4-7  local time, seconds since 1970-01-01 in local time   [optional]
//   byte  8    alert type: 'W' message, 'C' phone call, 'V' WhatsApp call, 'X' clear [optional]
//   bytes 9..  alert name, ASCII, up to ALERT_MAX_LEN                [optional]
//   2- and 4-byte payloads from older app versions are still accepted.
//   Fits the default 20-byte BLE write (8 + 1 + 11).
//
// Navigation message (bytes 0-1 = 0xFE 0xFF, i.e. 0xFFFE, never a real RPM):
//   byte  2    maneuver (NavManeuver, 0 = route ended)
//   byte  3    roundabout exit number (0 = none/unknown)
//   bytes 4-5  distance to the maneuver in metres (uint16, 0xFFFF = unknown)
//   bytes 6-13 distance text as Maps shows it, ASCII, NUL-padded (NAV_DIST_LEN)
//   bytes 14.. road name, ASCII (up to NAV_ROAD_LEN)
//   Needs a raised MTU for the full road name; with the default MTU it is cut to 6 chars.
//
// Weather message (bytes 0-1 = 0xFD 0xFF, i.e. 0xFFFD), 14 bytes:
//   2 WMO code, 3 flags (bit0 day, bit1 valid), 4 temp C (int8), 5 feels-like C (int8),
//   6 wind mph, 7 gust mph, 8 minutes to rain (255 = dry 3 h), 9 rain % next hour,
//   10 max rain % next 3 h, 11 high C (int8), 12 low C (int8), 13 forecast age in minutes.
//
// Trip message (bytes 0-1 = 0xFC 0xFF, i.e. 0xFFFC), 12 bytes:
//   2-4 distance in hundredths of a mile (uint24), 5-6 ride minutes, 7-8 moving minutes,
//   9 max mph, 10 flags (bit0 = trip started), 11 reserved.
//
// Music message (bytes 0-1 = 0xFA 0xFF, i.e. 0xFFFA), up to 74 bytes:
//   2 flags (bit0 playing, bit1 a track is present), then the title (ASCII, up to 40),
//   a 0 byte, and the artist (ASCII, up to 30). Needs the raised MTU; with the default MTU
//   the text is cut to fit. Flags 0 with no text means nothing is playing.
//
// Engine message (bytes 0-1 = 0xFB 0xFF, i.e. 0xFFFB), 6 bytes:
//   2 flags (bit0 coolant valid, bit1 voltage valid), 3 coolant in degrees C + 40,
//   4-5 battery voltage in tenths of a volt (uint16).
#define ALERT_MAX_LEN 11
#define BLE_MTU 185

#define ALERT_MESSAGE 'W'
#define ALERT_CALL    'C'
#define ALERT_WA_CALL 'V'
#define ALERT_CLEAR   'X'

namespace RpmLink {
void begin();
bool clientConnected();
uint16_t rpm();
int speedKmh();            // -1 if the phone has no speed
uint8_t gear();            // 1..5, 0 = unknown (worked out by the phone from RPM / speed)
uint32_t lastUpdateMs();   // millis() of the last received RPM, 0 if never

// Returns true once per newly received time value.
bool takeTime(uint32_t &localEpoch, uint32_t &rxMs);

// Returns true once per newly received alert, giving its type and name (empty for clear).
bool takeAlert(char &type, char *buf, size_t n);

// Returns true once per newly received navigation message.
bool takeNav(NavInfo &out);

// Returns true once per newly received weather message.
bool takeWeather(WeatherInfo &out);

// Returns true once per newly received trip message.
bool takeTrip(TripInfo &out);

// Returns true once per newly received engine message.
bool takeEngine(EngineInfo &out);

// Returns true once per newly received music message.
bool takeMusic(MusicInfo &out);
}  // namespace RpmLink

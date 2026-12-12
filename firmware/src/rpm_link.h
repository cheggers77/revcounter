#pragma once
#include <Arduino.h>

// BLE peripheral that receives data from the phone. Payload (all little-endian):
//   bytes 0-1  RPM (uint16). 0xFFFF = no bike data in this message (time only).
//   bytes 2-3  speed in km/h (uint16). 0xFFFF = unknown.            [optional]
//   bytes 4-7  local time, seconds since 1970-01-01 in local time   [optional]
//   bytes 8..  alert text, ASCII, up to ALERT_MAX_LEN (e.g. WhatsApp sender) [optional]
// 2- and 4-byte payloads from older app versions are still accepted.
// The whole payload fits the default 20-byte BLE write (8 + 12).
#define ALERT_MAX_LEN 12

namespace RpmLink {
void begin();
bool clientConnected();
uint16_t rpm();
int speedKmh();            // -1 if the phone has no speed
uint32_t lastUpdateMs();   // millis() of the last received RPM, 0 if never

// Returns true once per newly received time value.
bool takeTime(uint32_t &localEpoch, uint32_t &rxMs);

// Returns true once per newly received alert, copying its text into buf.
bool takeAlert(char *buf, size_t n);
}  // namespace RpmLink

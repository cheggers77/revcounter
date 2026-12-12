#pragma once
#include <Arduino.h>

// BLE peripheral that receives RPM and speed from the phone.
// Payload written by the phone: uint16 LE RPM, then optionally uint16 LE speed in km/h
// (0xFFFF = unknown). A 2-byte payload (RPM only) is also accepted.
namespace RpmLink {
void begin();
bool clientConnected();
uint16_t rpm();
int speedKmh();            // -1 if the phone has no speed
uint32_t lastUpdateMs();   // millis() of the last received value, 0 if never
}  // namespace RpmLink

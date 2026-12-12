#pragma once
#include <Arduino.h>

// BLE peripheral that receives RPM from the phone.
// Payload written by the phone: uint16 little-endian RPM.
namespace RpmLink {
void begin();
bool clientConnected();
uint16_t rpm();
uint32_t lastUpdateMs();  // millis() of the last received value, 0 if never
}  // namespace RpmLink

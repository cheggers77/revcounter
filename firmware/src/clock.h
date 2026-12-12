#pragma once
#include <Arduino.h>

// Wall clock. Set from the phone's local time; persisted in the onboard
// PCF85063 RTC so it is available after a power cycle before the phone connects.
namespace Clock {
void begin();                                     // starts I2C and reads the RTC
void sync(uint32_t localEpoch, uint32_t rxMs);    // time received from the phone
bool valid();
// Formats "HH:MM" (24 h) into buf. Returns false (and writes nothing) if not valid.
bool format(char *buf, size_t n);
}  // namespace Clock

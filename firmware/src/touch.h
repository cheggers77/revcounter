#pragma once
#include <Arduino.h>

// Touch screen (CST9217) used to change screen: tap the right half for the next screen,
// the left half for the previous one. Only whole taps count (finger down and up quickly
// without sliding), so a hand resting on the gauge or a long smear does nothing.
namespace Touch {

enum class Event : uint8_t { None, Next, Prev };

// Call after Wire has been started (Clock::begin does that). Returns false if the
// controller did not answer; the gauge then just works with the BOOT button.
bool begin();

// Call every loop. Returns a tap event once, then None.
Event poll(uint32_t nowMs);

}  // namespace Touch

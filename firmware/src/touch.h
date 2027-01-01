#pragma once
#include <Arduino.h>

// Touch screen (CST9217):
//  - tap the right half for the next screen, the left half for the previous one
//  - swipe up for brighter, swipe down for dimmer
//  - swipe left or right: reported as SwipeLeft / SwipeRight (main.cpp uses them for the
//    previous / next track on the music screen)
//  - press and hold (about 1.2 s) without moving to switch between dark and light mode
// Only whole gestures count (finger down, move or not, finger up), so a hand resting on the
// gauge or a long smear does nothing.
namespace Touch {

enum class Event : uint8_t { None, Next, Prev, BrightUp, BrightDown, ToggleTheme, SwipeLeft, SwipeRight };

// Call after Wire has been started (Clock::begin does that). Returns false if the
// controller did not answer; the gauge then just works with the BOOT button.
bool begin();

// Call every loop. Returns a gesture once, then None.
Event poll(uint32_t nowMs);

}  // namespace Touch

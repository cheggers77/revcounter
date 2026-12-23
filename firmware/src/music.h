#pragma once
#include <Arduino.h>

// Must match MusicInfo.TITLE_LEN / ARTIST_LEN in android/.../Music.kt.
#define MUSIC_TITLE_LEN  40
#define MUSIC_ARTIST_LEN 30

// What the phone is playing. Text is printable ASCII (the built-in font).
struct MusicInfo {
  char title[MUSIC_TITLE_LEN + 1] = {0};
  char artist[MUSIC_ARTIST_LEN + 1] = {0};
  bool valid = false;    // a track is present
  bool playing = false;  // false = paused
};

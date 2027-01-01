#pragma once
#include <Arduino.h>

// Must match MusicInfo.TITLE_LEN / ARTIST_LEN in android/.../Music.kt.
#define MUSIC_TITLE_LEN  40
#define MUSIC_ARTIST_LEN 30

// Album art is at most this many pixels each way (RGB565). Must match MusicArt.SIZE in
// android/.../MusicArt.kt.
#define MUSIC_ART_MAX 128

// What the phone is playing. Text is printable ASCII (the built-in font).
struct MusicInfo {
  char title[MUSIC_TITLE_LEN + 1] = {0};
  char artist[MUSIC_ARTIST_LEN + 1] = {0};
  bool valid = false;    // a track is present
  bool playing = false;  // false = paused
};

// Track length and position, sent separately from the text. The phone sends the position
// at the moment of sending; the gauge counts on from there while playing.
struct MusicTime {
  uint16_t durationSec = 0;
  uint16_t posSec = 0;
  bool playing = false;
  bool valid = false;  // the phone knows the length and position
};

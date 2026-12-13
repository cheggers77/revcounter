#pragma once
#include <Arduino.h>

// Weather from the phone (fetched from Open-Meteo). Matches android/.../Weather.kt.
struct WeatherInfo {
  bool valid = false;
  uint8_t code = 0;          // WMO weather code
  bool isDay = true;
  int8_t tempC = 0;
  int8_t feelsC = 0;
  uint8_t windMph = 0;
  uint8_t gustMph = 0;
  uint8_t rainInMin = 255;   // minutes until rain (0 = raining now), 255 = dry for 3 h
  uint8_t rainProb1h = 0;    // % chance of rain in the next hour
  uint8_t rainProb3h = 0;    // highest % chance over the next 3 hours
  int8_t highC = 0;
  int8_t lowC = 0;
  uint8_t ageMin = 0;        // how old the forecast was when the phone sent it
};

// Icon groups for WMO codes.
enum class WeatherIcon : uint8_t { Clear, PartCloud, Cloud, Fog, Drizzle, Rain, Snow, Thunder };

inline WeatherIcon weatherIcon(uint8_t code) {
  if (code == 0 || code == 1) return WeatherIcon::Clear;
  if (code == 2) return WeatherIcon::PartCloud;
  if (code == 3) return WeatherIcon::Cloud;
  if (code == 45 || code == 48) return WeatherIcon::Fog;
  if (code >= 51 && code <= 57) return WeatherIcon::Drizzle;
  if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return WeatherIcon::Rain;
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return WeatherIcon::Snow;
  if (code >= 95) return WeatherIcon::Thunder;
  return WeatherIcon::Cloud;
}

inline const char *weatherName(uint8_t code) {
  switch (code) {
    case 0: return "Clear";
    case 1: return "Mostly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: case 73: case 75: case 77: return "Snow";
    case 80: case 81: case 82: return "Showers";
    case 85: case 86: return "Snow showers";
    case 95: case 96: case 99: return "Thunderstorm";
    default: return "Weather";
  }
}

# Motorcycle rev counter

Triumph Street Twin (2016) -> OBD2 Bluetooth adapter -> Android phone -> BLE -> ESP32-S3 AMOLED gauge.

```
Bike --OBD--> Vgate adapter --BT--> Android app --BLE--> ESP32-S3 (Waveshare AMOLED 1.75)
```

Target board: Waveshare ESP32-S3-Touch-AMOLED-1.75 (466x466 round, CO5300 over QSPI).

## Status

The firmware and the Android app both compile, but neither has been run on real hardware yet.
Treat the display setup (CO5300 over QSPI), the RTC code and the OBD adapter handling as
unverified until they have been tested on the board, the phone and the bike.

## Layout

- `firmware/`: PlatformIO project (Arduino framework, Arduino_GFX, native BLE).
- `android/`: Android Studio project (Kotlin, no third-party libraries).

## BLE protocol (phone -> gauge)

| Item | Value |
|---|---|
| Device name | `RevCounter` |
| Service UUID | `7d6c0001-5a3b-4f1e-9c2d-1b8e4a6f0001` |
| RPM characteristic | `7d6c0002-5a3b-4f1e-9c2d-1b8e4a6f0001` (write / write without response) |
| Payload | Little-endian: `uint16` RPM (`0xFFFF` = no bike data, time only), `uint16` speed: bits 0-11 km/h, bits 12-15 gear, 0 = unknown (`0xFFFF` = no speed), `uint32` phone local time in seconds since 1970 (timezone and summer time applied). Optionally followed by an alert: 1 type byte (`W` WhatsApp message, `C` phone call, `V` WhatsApp call, `X` clear call) and up to 11 ASCII name bytes. Max 20 bytes. 2- and 4-byte payloads are also accepted |
| Navigation message | Starts `FE FF` (0xFFFE, never a real RPM), then maneuver code (see `firmware/src/nav.h`, 0 = route ended), roundabout exit number, `uint16` metres to the turn (`0xFFFF` = unknown), 8-byte distance text as Maps shows it, then the road name (up to 24 chars). Needs the raised MTU (the app requests 185); with the default MTU the road name is cut to 6 characters |

Engine message (6 bytes, `FB FF` marker): flags (bit0 coolant valid, bit1 voltage valid),
coolant in C + 40 (uint8), battery volts x 10 (uint16). Sent every 3 s.

The same UUIDs live in `firmware/src/config.h` and `android/.../Uuids.kt`.

## Firmware

1. Install PlatformIO (VS Code extension or `pip install platformio`).
2. Connect the board over USB-C.
3. In `firmware/` run `pio run -t upload`, then `pio device monitor`.

Tunables are in `firmware/src/config.h`: `MAX_RPM`, `SHIFT_RPM`, `REDLINE_RPM`, brightness.
The defaults are 8000 (scale end) / 5000 (shift light) / 6000 (redline). The Street Twin's
rev limiter is 7000. The shift point is a guess; adjust it to taste.

Screens (BOOT button short press, or tap the right half of the touch screen, cycles forward;
tap the left half to go back): speed and revs (speed in the middle of the RPM
arc), revs only, retro, speed only, trip, engine, battery, music, weather, navigation. Speed is shown
in mph.

Music screen: shows what the phone is playing (title, artist, and a play or pause icon). The
app reads the phone's active media sessions through the same notification access used for
the alerts, so it works with Spotify, YouTube Music and similar players. Only plain ASCII
can be shown (accents are dropped; other scripts show "Unsupported text"), and long titles
are wrapped to two lines. It is display only, with no controls yet. There is a checkbox in
the app to turn it off. Demo mode shows a fake track. Not tested on the board or phone.

Battery screen: the gauge board's own lithium cell (read from the AXP2101 power chip over I2C),
with a battery graphic, percentage, "CHARGING" / "ON BATTERY" / "FULL" and the cell voltage.
Green above 40%, amber to 15%, red below. With no cell fitted it says "NO BATTERY". The
charger settings are left as the board has them. Not tested on the board. Demo mode fakes a
battery that drains and charges.

Engine screen: coolant temperature (OBD PID 05) and battery voltage (PID 42), read by the
phone about every 6 seconds so RPM updates stay fast. Below 70 C it shows "WARMING UP" in
amber with a warm-up bar; at 70 C it turns green with "WARMED UP", and a "WARMED UP" pop-up
shows for 6 seconds on whichever screen you are on (only if the app saw the bike warm up, not
if it was already warm when the app connected). At 110 C or more a flashing red "OVERHEATING"
banner shows on every screen until it falls below 105 C. If the battery is below 12.5 V for
6 seconds with the engine running (over 900 rpm), a red "LOW VOLTAGE" banner shows. Values
older than 15 seconds are dropped. If the bike does not answer PID 05 or 42, the app stops
asking after 5 tries. In demo mode the screen fakes a 25 to 95 C warm-up over 70 seconds.
The limits are in `firmware/src/config.h` (`ENGINE_*`). They are untested on the bike.

Retro screen: a classic analogue rev counter. Black face with cream serif numerals 0-8,
ticks every 250 rpm, a red zone printed on the dial from the redline, a red-orange needle
with a counterweight and chrome hub, and a chrome bezel. Speed shows in a three-drum
"odometer" window (leading zeros dimmed), with the gear in a small round window and the
clock below. Instead of the thin edge ring, the bezel itself lights up amber / flashing red
for the shift light, and green / blue for alerts. Uses smooth GFX fonts (see
`firmware/src/fonts/README.md`).

Gear indicator: the app works out the gear from RPM / speed (fixed for each gear) and learns
the five gears from steady riding, remembering them between rides. It shows nothing until all
5 gears have been found (the app status says how many so far), and nothing below about 9 mph,
with the clutch in or while changing gear. Shown as a boxed digit: right of the speed, under
the RPM, under MPH, and as "G3" on the Nav screen. "Reset gear learning" in the app starts
again (needed after a sprocket or tyre size change). Demo mode cycles a fake gear 1-5.

Speed source: the app asks the bike for speed over OBD (PID 0D). If the bike answers, that
is used. If it does not (or stops answering), the app uses the phone's GPS speed instead;
after 5 unanswered requests it stops asking the bike, so RPM updates stay fast. The app's
status shows which source is in use. GPS speed needs location permission and the phone's
location switched on, and reads 0 below about 2 mph (GPS is too noisy there).
Hold BOOT for 1 second to toggle a demo sweep (no phone needed).

Clock: a 24-hour `HH:MM` clock is shown at the bottom of every screen. The phone sets it
(once a second, even when the bike adapter is not connected) and the time is saved in the
board's PCF85063 RTC, so it shows after a power cycle before the phone connects. Whether the
RTC keeps time while the board is unpowered depends on the board's backup supply; if it has
none, the clock appears once the phone connects.

Corporate networks that re-sign HTTPS (for example Zscaler) can make PlatformIO's package
downloads fail with `CERTIFICATE_VERIFY_FAILED`. If that happens, add your network's root
certificate to the Python `certifi` bundle that PlatformIO uses, or build from a network
without HTTPS inspection.

Display states: `WAITING FOR PHONE` (no BLE client), `NO DATA` (connected, nothing received
for 1.5 s), live RPM otherwise. The ring around the edge turns amber at the shift point and
flashes red at the redline.

## Android app

1. Open `android/` in Android Studio and let it sync. If it asks, generate the Gradle wrapper
   (`gradle-wrapper.properties` is included; the wrapper jar and scripts are not).
2. Run on your phone.
3. Pair the OBD adapter in Android's Bluetooth settings if it is a Bluetooth Classic adapter.
   BLE adapters usually do not appear as paired, so use "Scan for BLE adapters".
4. Pick the adapter, leave the type on Auto-detect (or choose it manually), press Start.

The app runs as a foreground service, so it keeps relaying with the screen off. Close other
apps (Torque, Car Scanner) first: most adapters allow only one connection.

If your adapter is a BLE model, Auto-detect uses BLE. If it is Classic, it uses SPP. If the
type is unknown, it tries SPP then BLE. BLE adapters are discovered generically (first
service with a notify and a write characteristic), which works for common FFF0/FFE0/18F0
layouts but is untested against your exact adapter.

## Trip screen

Distance (miles, one decimal), ride time (from the first movement of the trip), max speed
(mph) and moving time. Worked out on the phone from the same speed the gauge shows (bike OBD,
else phone GPS) and saved, so a trip survives the app restarting; it keeps counting even while
the gauge is not connected. Max speed only counts a speed seen on two readings in a row, so a
single GPS glitch cannot set it. Demo mode does not add to the trip.

A new trip starts with "Reset trip" in the app, or automatically when the relay is started
after more than 2 hours without riding.

## Weather screen

The app fetches the forecast for your location every 10 minutes from
[Open-Meteo](https://open-meteo.com/) (free, no account or API key) and sends it to the gauge
once a minute. Only an approximate location is sent to Open-Meteo: latitude/longitude rounded
to 2 decimals (about 1 km). The phone needs internet and location.

The screen shows: the condition and an icon (16 Meteocons icons with day / night versions:
clear, partly cloudy, overcast, fog, drizzle, rain, sleet, snow, showers, snow showers,
thunderstorm), the temperature in C, feels-like and wind/gusts in mph, a rain line ("RAIN IN 25
MIN", "RAINING NOW", "60% RAIN NEXT 3H" or "DRY NEXT 3H"), today's high/low, and "ICE RISK"
at 3 C or below. If the phone goes away the last forecast stays, with "Updated N min ago"
after 30 minutes, and is dropped after 2 hours. Turn it off in the app with "Fetch weather".

Weather icons: [Meteocons](https://meteocons.com) by Bas Milius, MIT License (see
`firmware/src/icons/METEOCONS_LICENSE`). They are converted to 150x150 RGB565 bitmaps,
pre-blended onto black, in `firmware/src/icons/weather_icons.h` (about 700 KB of flash). To
regenerate (for example at a different size), get the SVGs from the npm package
`@bybas/weather-icons` (`design/fill/export`), install [resvg](https://github.com/linebender/resvg)
and Pillow, then run:

```
python3 tools/weather_icons.py <path>/design/fill/export firmware/src/icons/weather_icons.h preview.png
```

## Navigation (Google Maps)

While Google Maps is navigating, the app reads its turn-by-turn notification (same
notification access as the alerts) and sends the next turn to the gauge:

- **Nav screen** (4th screen on the BOOT button): a large arrow for the turn, the distance
  as Maps shows it, the road name, speed at the top and the clock at the bottom.
  "NO ROUTE" when nothing is being navigated.
- **Turn pop-up** on the other screens when the next turn is within about 400 m
  (a quarter of a mile). A message or call pop-up takes priority over it.

Recognised turns: straight / continue, left, right, slight and sharp left/right, keep
left/right, U-turn, merge, roundabout (with the exit number in the ring) and destination.
Anything else shows a "?" with the distance and road. The route clears when Maps' notification
goes away, or after 10 seconds without updates.

How it works: the app parses the notification's visible text (English wording such as
"Turn left onto High St", distances like "0.3 mi" or "200 yd"). Google does not publish this
format and can change it in any Maps update, so this is the most fragile feature here.

Checking it:

1. "Test navigation" in the app runs a 30-second simulated route (left turn, roundabout
   2nd exit, destination) through the same parser and on to the gauge.
2. With a real route running in Google Maps, the app's "Nav debug" line shows the raw
   notification text and what it was parsed as. If a turn is wrong, that line has what is
   needed to fix the parser.

## Alerts: WhatsApp messages and incoming calls

Names only. Message text is never read or sent to the gauge.

- **WhatsApp message** (WhatsApp or WhatsApp Business): "WHATSAPP" and the sender's name for
  5 seconds, with a steady green ring. For group messages the name is the member who sent it.
- **Incoming phone call:** "INCOMING CALL" and the caller (contact name, or the number if
  unknown), with a blinking blue ring.
- **Incoming WhatsApp call:** "WHATSAPP CALL" and the caller, with a blinking green ring.
- A call pop-up stays while it rings and clears when the call is answered or ends (or after
  20 seconds at most). The shift/redline ring takes priority over alert rings.

Calls are detected from Android's call-category notifications, so no phone or call-log
permission is needed and any dialer app works. Each type has its own toggle in the app.

Setup on the phone:

1. In the app, tap "Grant notification access" and turn on "BikeStat Relay message alerts".
2. On Android 13+, an app installed from an APK file may show "Restricted setting" and refuse.
   Go to Settings > Apps > BikeStat Relay, open the three-dot menu, choose
   "Allow restricted settings", then try step 1 again.
3. Start the relay and use "Send test message alert" / "Send test call" to check end to end.

Limits: names are reduced to plain ASCII and 11 characters (the gauge's built-in font has no
emoji or accented letters). Long unknown numbers show their last 11 digits. Muted chats produce
no notification, so no alert. How the caller name is laid out varies by dialer app, so check
it once on your phone. The BLE link is not encrypted, so the name could be read by a nearby
BLE sniffer.

## Test in stages

1. Gauge alone: flash the firmware, press BOOT, confirm the demo sweep draws.
2. Phone to gauge: in the app tick "Demo mode", press Start. The gauge should leave
   `WAITING FOR PHONE` and sweep. This tests BLE without the bike.
3. Full chain: untick demo, select the adapter, ignition on, press Start.

## Mounting and power on the bike

- Use an automotive-rated 12V to 5V buck converter, fused, on a switched feed.
- The board is not waterproof. Use a sealed enclosure with a clear cover.
- The BLE link needs the phone nearby with Bluetooth on and battery optimisation disabled
  for the app.

## Known limits

- Fonts are the built-in Arduino_GFX bitmap fonts, scaled up. A custom font would look nicer.
- Only RPM (PID 0C), speed (PID 0D), coolant temperature (PID 05) and battery voltage (PID 42)
  are read. Other PIDs could be added in `ElmRpmReader`.
- Touch: tap the right half = next screen, left half = previous, swipe up = brighter, swipe
  down = dimmer (5 levels, a bar shows for 1.5 s, the level is saved across power cycles),
  press and hold about 1.2 s = switch between dark and light mode (also saved). Light mode
  uses dark text on an off-white background; the retro dial stays dark. A bright full-white
  AMOLED screen uses more power and gets warmer than the dark theme.
  It has not been tested on the board. If left/right is reversed or acts as up/down, set
  `TOUCH_FLIP_X` or `TOUCH_SWAP_XY` in `config.h`; if swiping up dims, set `TOUCH_FLIP_Y`.
  Taps and swipes are printed on the serial monitor to help with that.
- The phone reads speed on every third poll to keep RPM updates fast.
- The AMOLED can burn in over a long time with static elements. Keep brightness sensible.

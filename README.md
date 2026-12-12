# Motorcycle rev counter

Triumph Street Twin (2016) -> OBD2 Bluetooth adapter -> Android phone -> BLE -> ESP32-S3 AMOLED gauge.

```
Bike --OBD--> Vgate adapter --BT--> Android app --BLE--> ESP32-S3 (Waveshare AMOLED 1.75)
```

Target board: Waveshare ESP32-S3-Touch-AMOLED-1.75 (466x466 round, CO5300 over QSPI).

## Status

Everything here was written without being compiled or run. The build tools (PlatformIO,
Android SDK) are not available in the environment where the code was created. Expect to fix a
few build errors on first compile, and treat the display setup as unverified until it runs on
real hardware.

## Layout

- `firmware/`: PlatformIO project (Arduino framework, Arduino_GFX, native BLE).
- `android/`: Android Studio project (Kotlin, no third-party libraries).

## BLE protocol (phone -> gauge)

| Item | Value |
|---|---|
| Device name | `RevCounter` |
| Service UUID | `7d6c0001-5a3b-4f1e-9c2d-1b8e4a6f0001` |
| RPM characteristic | `7d6c0002-5a3b-4f1e-9c2d-1b8e4a6f0001` (write / write without response) |
| Payload | 8 bytes, little-endian: `uint16` RPM (`0xFFFF` = no bike data, time only), `uint16` speed in km/h (`0xFFFF` = unknown), `uint32` phone local time in seconds since 1970 (timezone and summer time applied). 2- and 4-byte payloads are also accepted |

The same UUIDs live in `firmware/src/config.h` and `android/.../Uuids.kt`.

## Firmware

1. Install PlatformIO (VS Code extension or `pip install platformio`).
2. Connect the board over USB-C.
3. In `firmware/` run `pio run -t upload`, then `pio device monitor`.

Tunables are in `firmware/src/config.h`: `MAX_RPM`, `SHIFT_RPM`, `REDLINE_RPM`, brightness.
The defaults (8000 / 6000 / 7000) are guesses. Check your bike's real redline.

Screens (BOOT button, short press cycles): speed and revs (speed in the middle of the RPM
arc), revs only, speed only. Speed is shown in mph, converted from the bike's km/h value.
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

## WhatsApp alerts

When a WhatsApp (or WhatsApp Business) message arrives, the gauge shows "WHATSAPP" and the
sender's name for 5 seconds, with a green ring at the edge (the shift/redline ring takes
priority). For group messages the name is the member who sent it. Only the name is used:
message text is never read or sent to the gauge.

Setup on the phone:

1. In the app, tap "Grant notification access" and turn on "Rev Relay message alerts".
2. On Android 13+, an app installed from an APK file may show "Restricted setting" and refuse.
   Go to Settings > Apps > Rev Relay, open the three-dot menu, choose
   "Allow restricted settings", then try step 1 again.
3. Start the relay and tap "Send test alert to gauge" to check it end to end.

Limits: names are reduced to plain ASCII and 12 characters (the gauge's built-in font has no
emoji or accented letters). Muted chats produce no notification, so no alert. The BLE link is
not encrypted, so the name could be read by a nearby BLE sniffer.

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
- Only RPM (PID 0C) and speed (PID 0D) are read. Other PIDs could be added in `ElmRpmReader`.
- Screens are switched with the BOOT button. Touch (CST9217) is not wired up yet.
- The phone reads speed on every third poll to keep RPM updates fast.
- The AMOLED can burn in over a long time with static elements. Keep brightness sensible.

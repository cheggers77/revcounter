# Changelog

## 1.6.2

- **Bigger trip line** on the navigation screen (needs a reflashed gauge): the arrival time
  and time left now use the 24-point font instead of 18-point.

## 1.6.1

- **Time left on the trip line** (app only, no reflash needed): on a real route Google Maps
  only gives the arrival time. The app now works out the time left from it and adds it, e.g.
  "14:32 ETA  18 min". Maps does not send the distance left, so it is not shown. Not tested
  on the phone yet.

## 1.6.0

Needs the new app and a reflashed gauge. Not tested on the phone or the gauge yet.

- **Trip line on the navigation screen:** time left, distance left and arrival time, as
  Google Maps shows them in its notification (for example "18 min  8.2 mi  14:32 ETA"),
  under the speed at the top. The text is passed on as Maps writes it, not worked out, so it
  follows the phone's language and units.
- **Google's own turn arrow** on the navigation screen and in the turn pop-up on the other
  screens, in place of the arrow the gauge draws from the instruction text. The app takes the
  picture from the Maps notification and sends it as a 144 x 144 mask, coloured on the gauge
  to suit dark or light mode. It goes over Bluetooth in pieces at low priority (before album
  art), so it appears about a second after each new instruction; until then, or if Maps sends
  no picture, the gauge's own arrow is shown.
- The "Nav debug" line in the app now also shows the trip text and what arrow was found.
- New message `0xFFF7` (turn arrow); the navigation message gains the trip line after the
  road. Both are described in `rpm_link.h`. Older firmware ignores them.

## 1.5.2

- **Track skip for Apple Music** (app only, no reflash needed): the swipe reached Apple Music
  but it ignored the direct skip command. The app now sends a media button press (like a
  headphone or car "next" button), and only falls back to the direct command if the player
  refuses the button. The "Swipe control" line says which way was used. Not tested on the
  phone yet.

## 1.5.1

- **Track skip fix attempt** (app only, no reflash needed): the gauge showed "NEXT" but the
  song did not change. On each swipe the app now asks Android for the current music players
  instead of using the list from the last track change.
- **New status line "Swipe control"** in the app: whether the phone subscribed to the
  gauge's command channel, and what the last swipe did (which app it went to, or why it was
  not sent). Not tested on the phone yet.

## 1.5.0

- **Track control from the gauge** (needs the new app and a reflashed gauge; not tested on the
  gauge or the phone yet): on the music screen, swipe left for the previous track and swipe
  right for the next one. The screen shows "< PREVIOUS" or "NEXT >" for a moment. A sideways
  swipe needs at least 100 pixels of travel (`TOUCH_HSWIPE_MIN`) and only counts on the music
  screen. There is no play/pause gesture.
  - The gauge now has a second Bluetooth characteristic (`7d6c0003-...`) that it notifies the
    phone on; the app subscribes to it and skips the track on the music app that is playing.
  - An older app ignores the new characteristic, and an older gauge has none, so the two
    still work together; swipes just do nothing until both are updated.

## 1.4.0

- **Music screen: track progress and album art** (needs the new app and a reflashed gauge;
  not tested on the gauge or the phone yet):
  - A progress bar with the time played and the track length, when the music app reports
    them. The gauge counts on by itself while playing, and the phone re-sends the position
    every 5 s and after a seek.
  - The album art, 128 x 128 pixels, in place of the play/pause icon. The phone crops it to a
    square and sends it over Bluetooth in pieces at low priority, so it appears a few seconds
    after the track changes. While paused, pause bars are drawn over it. With no art, the big
    icon stays.
  - The "PAUSED" label is gone: the paused icon and the dimmed title show it.
  - Two new messages, `0xFFF9` (time) and `0xFFF8` (art), described in `rpm_link.h`. The
    existing music message is unchanged.
  - Art is only sent over a link with the raised MTU, and only for apps that put a picture
    (or a content / file address for one) in their media information.

## 1.3.1

- **More RPM readings per second** (needs the new app): the app asks the adapter for RPM with
  a trailing 1 (`010C1`), so the adapter answers on the first response instead of waiting out
  its reply timeout. If an adapter answers "?", the app falls back to plain `010C`. The pause
  between OBD requests is 80 ms (was 120 ms), and speed is read every fifth cycle (was every
  third). Not tested on the bike. If the adapter becomes unreliable, put
  `OBD_MIN_INTERVAL_MS` in `RelayService.kt` back to 120.
- **Needle glide** (needs a reflashed gauge): the retro dial was smooth in demo mode but
  jerky with real readings, which arrive about 6 times a second. The needle no longer
  extrapolates from the last two readings. Each new reading now makes it glide from where it
  is to the reading, taking about one reading interval, so it keeps moving. This adds some lag
  (about one interval, 150 to 200 ms). `RPM_GLIDE_PCT` in `config.h` trades lag for smoothness.
  The serial report also prints how many readings arrive per second and the longest gap.

- **Retro dial drawing** (needs a reflashed gauge): the fixed parts of the face (bezel, red
  zone, ticks, numerals, labels) are drawn once into a spare PSRAM buffer and copied over the
  screen each frame, instead of being redrawn every frame. Measured before this change: 7 fps,
  136 ms per frame on the retro screen; with only the cache, 8 fps, 120 ms, of which 87 ms was
  sending the whole frame to the panel. The retro screen now sends only the 16 x 16 pixel tiles
  that changed (the canvas records what each drawing call touches). Other screens still send
  the whole frame. The serial frame-rate line also shows how long sending the frame took.

## 1.3.0

- **Smoother, quicker needle** (needs the new app and a reflashed gauge):
  - The app now asks Android for a fast Bluetooth connection, and sends each RPM reading to
    the gauge as soon as it arrives (every 20 ms check) instead of on a 100 ms timer. A
    write that Android refuses as busy is retried once before the link is treated as lost.
  - The gauge works out how fast the revs are changing from the last two readings and carries
    that on for a short way (at most 100 rpm past the newest reading), then eases the needle
    with a filter based on elapsed time, not on frame count. See `RPM_*` in `config.h`.
  - Frame target raised from 30 to about 50 fps. The serial monitor prints the real frame
    rate and draw time every 5 s.
  - Not changed: how fast the app reads RPM from the adapter (about 6 readings a second).
- **Retro dial:** the speed window is bigger (24-point FreeMono Bold digits, 124 x 52 pixels),
  and the MPH label, gear circle and clock moved down to make room. With the needle at 0 rpm
  its tip passes through the window's top-left corner.

## 1.2.0

- **Light mode:** press and hold on the touch screen for about 1.2 s to switch between dark
  and light mode (dark text on an off-white background). The choice is saved. The retro dial
  stays dark in both modes, and weather icons sit on a dark tile in light mode.
- Gear box on the speed and revs screen moved slightly left, clear of the "7" on the arc.
- The phone app is unchanged apart from its version number.

## 1.1.0

Not yet tested on the bike. The firmware and app compile, but none of this has run on the
board, the phone or the Street Twin.

### New
- **Engine screen:** coolant temperature (OBD PID 05) and battery voltage (PID 42), with
  "warming up" and "warmed up" messages, a warm-up bar, and overheat (110 C) and low-voltage
  (below 12.5 V while running) warnings.
- **Music screen:** shows what the phone is playing (title, artist, play or pause) using the
  phone's media sessions. Display only, no controls yet.
- **Battery screen:** the gauge board's own lithium cell (charge, charging state, voltage),
  read from the AXP2101 power chip.
- **Touch:** tap the right half of the screen for the next screen, the left half for the
  previous one. Swipe up or down to change the brightness (5 levels, saved).
- **App renamed to BikeStat Relay**, with a new launcher icon. The package name is unchanged,
  so it installs over the old app.

### Changed
- All screens except the retro dial use Montserrat fonts (generated with `tools/gfxfont.py`).
- Brighter greys and blues and solid red warning banners, for sunlight.
- Redline set to 6000 rpm (the rev limiter is 7000).
- Gear box on the speed and revs screen moved so it no longer sits on the "7".

### Needs
- Reflash the gauge (`pio run -t upload` in `firmware/`) and install the new APK.
- Notification access in the app is used for alerts, navigation and now the music screen.

## 1.0.0

Rev counter with speed, gear, trip, weather, Google Maps navigation and WhatsApp / call alerts.

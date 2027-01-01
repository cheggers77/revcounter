package com.example.revrelay

import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.Looper
import android.os.SystemClock
import android.Manifest
import android.content.pm.PackageManager
import android.location.LocationListener
import android.location.LocationManager
import java.util.Locale
import kotlin.math.PI
import kotlin.math.roundToInt
import kotlin.math.sin

/** Status shared with the UI. Plain fields, polled by MainActivity. */
object RelayState {
    @Volatile var obd = "Idle"
    @Volatile var esp = "Idle"
    @Volatile var commands = "-"   // swipe control from the gauge: set up, and what the last swipe did
    @Volatile var rpm = -1
    @Volatile var speedKmh = -1      // the speed actually sent to the gauge
    @Volatile var speedSource = "-"  // "bike (OBD)", "GPS" or "-"
    @Volatile var gear = 0
    @Volatile var gearStatus = "not started"
    @Volatile var obdSpeed = "not checked yet"
    @Volatile var gps = "off"
    @Volatile var lastAlert = ""
    @Volatile var navDebug = ""
    @Volatile var obdLog = ""
    @Volatile var weather = "not started"
    @Volatile var trip = "-"
    @Volatile var running = false
}

/**
 * Foreground service: ELM327 adapter -> RPM -> ESP32 gauge over BLE.
 * Runs two threads: one reads RPM from the bike, one forwards the latest value to the gauge.
 */
@SuppressLint("MissingPermission")
class RelayService : Service() {

    companion object {
        const val ACTION_START = "com.example.revrelay.START"
        const val ACTION_STOP = "com.example.revrelay.STOP"
        const val ACTION_RESET_GEARS = "com.example.revrelay.RESET_GEARS"
        const val ACTION_RESET_TRIP = "com.example.revrelay.RESET_TRIP"
        const val EXTRA_ADDR = "addr"
        const val EXTRA_MODE = "mode"   // "auto" | "spp" | "ble"
        const val EXTRA_DEMO = "demo"
        private const val CHANNEL = "relay"
        private const val NOTIF_ID = 1
        private const val STALE_MS = 2000L
        private const val SPEED_STALE_MS = 4000L
        private const val GPS_STALE_MS = 3000L
        private const val OBD_SPEED_MAX_FAILS = 5   // then stop asking the bike for speed
        private const val GPS_STILL_MPS = 1.0f      // below ~2 mph, GPS speed is mostly noise
        private const val OBD_MIN_INTERVAL_MS = 80L    // at most ~12 OBD requests per second
        private const val RECONNECT_PAUSE_MS = 3000L   // let a struggling adapter recover
        private const val ENGINE_POLL_CYCLES = 40      // coolant and voltage: once per this many RPM cycles
        private const val ENGINE_STALE_MS = 20_000L    // older than this is not sent to the gauge
        private const val ENGINE_SEND_MS = 3000L
        private const val MUSIC_KEEPALIVE_MS = 5000L
    }

    @Volatile private var gpsKmh = -1
    @Volatile private var gpsKmhExact = 0.0   // unrounded, for the gear estimator
    @Volatile private var gpsAt = 0L
    private var locationManager: LocationManager? = null
    @Volatile private var lastLat = Double.NaN
    @Volatile private var lastLon = Double.NaN
    private val gpsListener = LocationListener { loc ->
        lastLat = loc.latitude
        lastLon = loc.longitude
        if (loc.hasSpeed()) {
            val mps = if (loc.speed < GPS_STILL_MPS) 0f else loc.speed
            gpsKmh = (mps * 3.6f).roundToInt()
            gpsKmhExact = mps * 3.6
            gpsAt = System.currentTimeMillis()
        }
    }

    // ---- weather ------------------------------------------------------------------------

    private var weatherThread: Thread? = null

    /** Where we are: the latest GPS fix, else the phone's last known location. */
    @SuppressLint("MissingPermission")
    private fun currentLocation(): Pair<Double, Double>? {
        if (!lastLat.isNaN()) return lastLat to lastLon
        if (!hasLocationPermission()) return null
        val lm = getSystemService(Context.LOCATION_SERVICE) as LocationManager
        for (p in listOf(LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER, LocationManager.PASSIVE_PROVIDER)) {
            val l = try { lm.getLastKnownLocation(p) } catch (_: Exception) { null } ?: continue
            return l.latitude to l.longitude
        }
        return null
    }

    /** Fetches the forecast every 10 minutes (retrying after a minute if it fails). */
    private fun weatherLoop() {
        while (run) {
            if (!getSharedPreferences("revrelay", Context.MODE_PRIVATE).getBoolean("weather", true)) {
                RelayState.weather = "off"
                WeatherBus.update(null)
                sleepQuiet(30_000)
                continue
            }
            val loc = currentLocation()
            if (loc == null) {
                RelayState.weather = "waiting for a location (location permission + phone location on)"
                sleepQuiet(30_000)
                continue
            }
            val next = try {
                val w = WeatherClient.fetch(loc.first, loc.second)
                WeatherBus.update(w)
                RelayState.weather = "updated " +
                    java.text.SimpleDateFormat("HH:mm", Locale.UK).format(java.util.Date()) + ": " + w.summary()
                10 * 60_000L
            } catch (e: Exception) {
                RelayState.weather = "fetch failed (${e.message ?: e.javaClass.simpleName}), retrying in 1 min"
                60_000L
            }
            sleepQuiet(next)
        }
    }

    // ---- gear indicator -----------------------------------------------------------------

    private val gearEstimator = GearEstimator(5)
    @Volatile private var demo = false
    private var gearFedAt = 0L      // timestamp of the last speed sample given to the estimator
    private var gearSavedAt = 0L

    private fun gearPrefs() = getSharedPreferences("revrelay", Context.MODE_PRIVATE)

    private fun loadGears() {
        gearEstimator.load(gearPrefs().getString("gear_bins", null))
        updateGearStatus()
    }

    private fun saveGears() {
        gearPrefs().edit().putString("gear_bins", gearEstimator.save()).apply()
    }

    /**
     * Feeds the estimator once per new speed reading (OBD or GPS), paired with the current RPM.
     * Not in demo mode: the fake data would teach it a gear that does not exist.
     * Returns the gear to show (0 = blank).
     */
    private fun updateGear(now: Long, rpmFresh: Boolean): Int {
        if (demo || !rpmFresh) return 0
        val (kmh, at) = when {
            now - latestSpeedAt < SPEED_STALE_MS -> latestSpeedKmh.toDouble() to latestSpeedAt
            now - gpsAt < GPS_STALE_MS -> gpsKmhExact to gpsAt
            else -> return 0
        }
        if (at != gearFedAt) {
            gearFedAt = at
            gearEstimator.addSample(latestRpm, kmh)
            updateGearStatus()
            if (now - gearSavedAt > 60_000) {
                gearSavedAt = now
                saveGears()
            }
        }
        return gearEstimator.gear
    }

    private fun updateGearStatus() {
        RelayState.gear = gearEstimator.gear
        RelayState.gearStatus = if (gearEstimator.centers.isNotEmpty()) {
            "learned (" + gearEstimator.centers.joinToString(" / ") { "%.0f".format(it) } + " rpm per km/h)"
        } else {
            "learning: ${gearEstimator.gearsFound} of 5 gears found (ride steadily in each gear)"
        }
    }

    // ---- trip computer ------------------------------------------------------------------

    private var trip: TripComputer? = null
    private var tripThread: Thread? = null

    /** Same choice of speed as the gauge (bike first, then GPS), unrounded, or null. */
    private fun exactSpeedKmh(now: Long): Double? = when {
        now - latestSpeedAt < SPEED_STALE_MS -> latestSpeedKmh.toDouble()
        now - gpsAt < GPS_STALE_MS -> gpsKmhExact
        else -> null
    }

    /**
     * Runs on its own so the trip keeps counting even while the gauge is not connected.
     * Not in demo mode: fake speeds would add fake miles.
     */
    private fun tripLoop() {
        val t = trip ?: return
        var lastSave = 0L
        while (run) {
            val now = System.currentTimeMillis()
            if (!demo) t.update(now, exactSpeedKmh(now))
            RelayState.trip = t.summary(now)
            if (now - lastSave > 30_000) {
                lastSave = now
                t.save()
            }
            sleepQuiet(200)
        }
        t.save()
    }

    /** Called from the app's "Reset gear learning" button. */
    fun resetGears() {
        gearEstimator.reset()
        saveGears()
        updateGearStatus()
    }

    private fun hasLocationPermission() =
        checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

    /** Phone GPS, used for speed when the bike does not report it. */
    private fun startGps() {
        if (!hasLocationPermission()) {
            RelayState.gps = "no location permission"
            return
        }
        val lm = getSystemService(Context.LOCATION_SERVICE) as LocationManager
        if (!lm.isProviderEnabled(LocationManager.GPS_PROVIDER)) {
            RelayState.gps = "phone location is switched off"
            return
        }
        try {
            lm.requestLocationUpdates(LocationManager.GPS_PROVIDER, 1000L, 0f, gpsListener, Looper.getMainLooper())
            locationManager = lm
            RelayState.gps = "on"
        } catch (e: Exception) {
            RelayState.gps = "failed: ${e.message}"
        }
    }

    private fun stopGps() {
        try { locationManager?.removeUpdates(gpsListener) } catch (_: Exception) {}
        locationManager = null
        RelayState.gps = "off"
    }

    @Volatile private var run = false
    @Volatile private var latestRpm = 0
    @Volatile private var latestAt = 0L
    @Volatile private var latestSpeedKmh = -1
    @Volatile private var latestSpeedAt = 0L
    @Volatile private var latestCoolantC: Int? = null
    @Volatile private var latestCoolantAt = 0L
    @Volatile private var latestVolts: Double? = null
    @Volatile private var latestVoltsAt = 0L
    private var obdThread: Thread? = null
    private var espThread: Thread? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            stopSelf()
            return START_NOT_STICKY
        }
        if (intent?.action == ACTION_RESET_GEARS) {
            resetGears()
            if (!run) stopSelf()
            return START_NOT_STICKY
        }
        if (intent?.action == ACTION_RESET_TRIP) {
            // If the relay is running, reset the live trip; otherwise just clear the saved one.
            (trip ?: TripComputer(getSharedPreferences("revrelay", Context.MODE_PRIVATE))).reset()
            RelayState.trip = "reset"
            if (!run) stopSelf()
            return START_NOT_STICKY
        }
        if (run) return START_NOT_STICKY

        startInForeground()
        val addr = intent?.getStringExtra(EXTRA_ADDR)
        val mode = intent?.getStringExtra(EXTRA_MODE) ?: "auto"
        val demo = intent?.getBooleanExtra(EXTRA_DEMO, false) ?: false

        run = true
        RelayState.running = true
        RelayState.rpm = -1
        RelayState.speedKmh = -1
        latestSpeedKmh = -1
        latestSpeedAt = 0L
        latestCoolantC = null
        latestVolts = null
        gpsKmh = -1
        gpsAt = 0L
        RelayState.obdSpeed = "not checked yet"
        this.demo = demo
        loadGears()
        trip = TripComputer(getSharedPreferences("revrelay", Context.MODE_PRIVATE)).also {
            if (it.newTripIfIdle(System.currentTimeMillis())) RelayState.trip = "new trip started"
        }
        startGps()

        obdThread = Thread({ if (demo) demoLoop() else obdLoop(addr, mode) }, "obd").also {
            it.isDaemon = true
            it.start()
        }
        espThread = Thread({ espLoop() }, "esp").also {
            it.isDaemon = true
            it.start()
        }
        weatherThread = Thread({ weatherLoop() }, "weather").also {
            it.isDaemon = true
            it.start()
        }
        tripThread = Thread({ tripLoop() }, "trip").also {
            it.isDaemon = true
            it.start()
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        val wasRunning = run
        run = false
        RelayState.running = false
        RelayState.obd = "Stopped"
        RelayState.esp = "Stopped"
        obdThread?.interrupt()
        espThread?.interrupt()
        weatherThread?.interrupt()
        tripThread?.interrupt()
        if (wasRunning) trip?.save()
        stopGps()
        // Keep what was learned this ride. (A reset-only start has already saved.)
        if (wasRunning && !demo) saveGears()
        super.onDestroy()
    }

    private fun startInForeground() {
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL, "BikeStat Relay", NotificationManager.IMPORTANCE_LOW)
        )
        val n: Notification = Notification.Builder(this, CHANNEL)
            .setContentTitle("BikeStat Relay running")
            .setContentText("Sending RPM to the gauge")
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setOngoing(true)
            .build()
        if (Build.VERSION.SDK_INT >= 29) {
            // The location type lets GPS keep working with the screen off. Only claim it when
            // permission is granted, otherwise Android 14 refuses to start the service.
            var type = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
            if (hasLocationPermission()) type = type or ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION
            startForeground(NOTIF_ID, n, type)
        } else {
            startForeground(NOTIF_ID, n)
        }
    }

    private fun publish(rpm: Int) {
        latestRpm = rpm
        latestAt = System.currentTimeMillis()
        RelayState.rpm = rpm
    }

    /** Speed from the bike (OBD) or the demo loop. */
    private fun publishSpeed(kmh: Int) {
        latestSpeedKmh = kmh
        latestSpeedAt = System.currentTimeMillis()
    }

    private fun publishCoolant(c: Int) {
        latestCoolantC = c
        latestCoolantAt = System.currentTimeMillis()
    }

    private fun publishVolts(v: Double) {
        latestVolts = v
        latestVoltsAt = System.currentTimeMillis()
    }

    /** Bike speed if it is fresh, else phone GPS speed if fresh, else -1 (shown as ---). */
    private fun currentSpeedKmh(now: Long): Int {
        val (kmh, source) = when {
            now - latestSpeedAt < SPEED_STALE_MS -> latestSpeedKmh to "bike (OBD)"
            now - gpsAt < GPS_STALE_MS -> gpsKmh to "GPS"
            else -> -1 to "-"
        }
        RelayState.speedKmh = kmh
        RelayState.speedSource = source
        return kmh
    }

    private fun sleepQuiet(ms: Long) {
        try { Thread.sleep(ms) } catch (_: InterruptedException) {}
    }

    // ---- Bike side -------------------------------------------------------------------

    private fun obdLoop(addr: String?, mode: String) {
        val manager = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        val device = try {
            manager.adapter?.getRemoteDevice(addr)
        } catch (e: Exception) {
            null
        }
        if (device == null) {
            RelayState.obd = "No adapter selected"
            return
        }

        val name = try { device.name } catch (_: SecurityException) { null } ?: device.address
        var attempt = 0
        while (run) {
            attempt++
            var transport: ObdTransport? = null
            val errors = ArrayList<String>()
            for (make in transportsFor(device, mode)) {
                if (!run) return
                RelayState.obd = "Connecting to $name (attempt $attempt)..."
                val t = make()
                if (t.open(device)) {
                    transport = t
                    break
                }
                errors += t.lastError
                t.close()
            }
            if (transport == null) {
                // Classic adapters take one connection at a time, so Torque (or another OBD
                // app) still running in the background is the most common cause.
                RelayState.obd = "Cannot connect to $name, retrying. Make sure Torque / other OBD " +
                    "apps are fully closed (force stop). Details: ${errors.joinToString("; ").take(300)}"
                sleepQuiet(3000)
                continue
            }

            val elm = ElmRpmReader(transport) { obdLog(it) }
            RelayState.obd = "Connected to $name, setting up adapter..."
            if (!elm.init()) {
                RelayState.obd = "Connected, but adapter setup failed (${elm.lastError}), retrying"
                transport.close()
                sleepQuiet(RECONNECT_PAUSE_MS)
                continue
            }

            RelayState.obd = "Connected (${elm.adapterId.ifEmpty { "ELM327" }}), reading RPM"
            var fails = 0
            var cycle = 0
            var speedFails = 0
            var speedSeen = false
            var coolantFails = 0
            var coolantSeen = false
            var voltFails = 0
            var voltSeen = false
            var lastRequest = 0L
            var adapterHung = false
            while (run && !adapterHung) {
                // Pace requests: cheap ELM327 clones lock up if asked back-to-back as fast as
                // they answer. ~8 requests a second is plenty for a smooth gauge.
                val wait = OBD_MIN_INTERVAL_MS - (System.currentTimeMillis() - lastRequest)
                if (wait > 0) sleepQuiet(wait)
                lastRequest = System.currentTimeMillis()

                val rpm = elm.readRpm()
                if (rpm == null) {
                    fails++
                    if (fails >= 5) {
                        // Is it the adapter that stopped, or just the bike not answering
                        // (ignition off, ECU busy)? Only reconnect if the adapter itself is silent.
                        if (elm.adapterAlive()) {
                            RelayState.obd = "Adapter OK but the bike is not answering RPM (ignition on?)"
                            fails = 0
                            sleepQuiet(1000)
                        } else {
                            adapterHung = true
                        }
                    }
                    continue
                }
                if (fails > 0 || !RelayState.obd.startsWith("Connected (")) {
                    RelayState.obd = "Connected (${elm.adapterId.ifEmpty { "ELM327" }}), reading RPM"
                }
                fails = 0
                publish(rpm)

                // Speed changes slowly, so read it on every fifth cycle to keep RPM fast.
                // A missing speed answer is not treated as a lost connection. If the bike
                // never answers, stop asking (GPS takes over) so RPM stays as fast as it can.
                val askSpeed = speedSeen || speedFails < OBD_SPEED_MAX_FAILS
                if (askSpeed && cycle % 5 == 0) {
                    sleepQuiet(OBD_MIN_INTERVAL_MS)  // same pacing as RPM requests
                    lastRequest = System.currentTimeMillis()
                    val kmh = elm.readSpeedKmh()
                    if (kmh != null) {
                        speedSeen = true
                        speedFails = 0
                        publishSpeed(kmh)
                        RelayState.obdSpeed = "supported"
                    } else if (!speedSeen && ++speedFails >= OBD_SPEED_MAX_FAILS) {
                        RelayState.obdSpeed = "not supported by the bike, using GPS"
                    }
                }
                // Coolant temperature and battery voltage change slowly: ask for each only once
                // every ENGINE_POLL_CYCLES cycles (about every 6 s), so RPM stays fast. Like
                // speed, if the bike never answers we stop asking.
                if (cycle % ENGINE_POLL_CYCLES == 1 && (coolantSeen || coolantFails < OBD_SPEED_MAX_FAILS)) {
                    sleepQuiet(OBD_MIN_INTERVAL_MS)
                    lastRequest = System.currentTimeMillis()
                    val c = elm.readCoolantC()
                    if (c != null) {
                        coolantSeen = true
                        coolantFails = 0
                        publishCoolant(c)
                    } else if (!coolantSeen) {
                        coolantFails++
                    }
                }
                if (cycle % ENGINE_POLL_CYCLES == 21 && (voltSeen || voltFails < OBD_SPEED_MAX_FAILS)) {
                    sleepQuiet(OBD_MIN_INTERVAL_MS)
                    lastRequest = System.currentTimeMillis()
                    val v = elm.readVoltage()
                    if (v != null) {
                        voltSeen = true
                        voltFails = 0
                        publishVolts(v)
                    } else if (!voltSeen) {
                        voltFails++
                    }
                }
                cycle++
            }
            transport.close()
            if (run) {
                RelayState.obd = "Adapter stopped answering, reconnecting in a moment..."
                // Give the adapter time to recover before opening a new connection.
                sleepQuiet(RECONNECT_PAUSE_MS)
            }
        }
    }

    // Last few OBD commands and replies, shown in the app to diagnose adapter problems.
    private val obdLines = ArrayDeque<String>()

    private fun obdLog(line: String) {
        synchronized(obdLines) {
            val t = java.text.SimpleDateFormat("HH:mm:ss", java.util.Locale.UK).format(java.util.Date())
            obdLines.addLast("$t $line")
            while (obdLines.size > 12) obdLines.removeFirst()
            RelayState.obdLog = obdLines.joinToString("\n")
        }
    }

    private fun transportsFor(device: BluetoothDevice, mode: String): List<() -> ObdTransport> {
        val spp: () -> ObdTransport = { SppTransport() }
        val ble: () -> ObdTransport = { BleObdTransport(applicationContext) }
        return when (mode) {
            "spp" -> listOf(spp)
            "ble" -> listOf(ble)
            else -> when (device.type) {
                BluetoothDevice.DEVICE_TYPE_LE -> listOf(ble)
                BluetoothDevice.DEVICE_TYPE_CLASSIC -> listOf(spp)
                else -> listOf(spp, ble)
            }
        }
    }

    /** Fake RPM for bench testing the phone -> gauge link without the bike. */
    private fun demoLoop() {
        RelayState.obd = "Demo mode (fake RPM)"
        val start = System.currentTimeMillis()
        while (run) {
            val t = (System.currentTimeMillis() - start) / 1000.0
            val rpm = (4000 + 3800 * sin(2 * PI * t / 12.0 - PI / 2)).toInt()
            publish(rpm)
            publishSpeed(rpm * 120 / 8000)  // fake speed that follows the revs
            // Fake warm-up: 25 C rising 1 C a second to 95 C, so the "warming up" and
            // "warmed up" states can be seen on the bench. Battery steady at 13.9 V.
            publishCoolant((25 + t).toInt().coerceAtMost(95))
            publishVolts(13.9)
            sleepQuiet(100)
        }
    }

    // ---- Gauge side ------------------------------------------------------------------

    private fun espLoop() {
        val link = EspLink(applicationContext)
        var lastTimeOnly = 0L
        var sentNavVersion = -1
        var lastNavSend = 0L
        var sentMusicVersion = -1
        var lastMusicSend = 0L
        var musicTimeDue = false  // send the track length and position after the music message
        // Album art goes out in pieces, at the lowest priority: 0 idle, 1 clear, 2 begin, 3 data, 4 end.
        var sentArtVersion = -1
        var artBytes: ByteArray? = null
        var artPhase = 0
        var artOffset = 0
        var artId = 0
        var artFails = 0
        var sentWeatherVersion = -1
        var lastWeatherSend = 0L
        var lastTripSend = 0L
        var lastEngineSend = 0L
        var sentRpmAt = 0L   // time of the newest RPM reading already sent to the gauge
        while (run) {
            if (!link.connected) {
                RelayState.esp = "Searching for gauge..."
                if (!link.connect(8000)) {
                    sleepQuiet(1000)
                    continue
                }
                RelayState.esp = "Connected to gauge (MTU ${link.mtu})"
                lastTimeOnly = 0L     // set the gauge clock straight away
                sentNavVersion = -1   // and re-send the current route
                sentWeatherVersion = -1  // and the weather
                sentMusicVersion = -1    // and what is playing
                sentArtVersion = -1      // and its album art
                artPhase = 0
                artFails = 0
            }
            val now = System.currentTimeMillis()
            val fresh = now - latestAt < STALE_MS
            val speed = currentSpeedKmh(now)
            val gear = updateGear(now, fresh)
            // One write per 20 ms loop, in priority order:
            //  1. an alert (message / call),
            //  2. navigation when it changed, or every 2 s while a route is active (keep-alive),
            //  3. bike data, sent as soon as a new RPM reading arrives (time rides along),
            //  4. time only, once a second, so the clock is set without the bike adapter.
            val alert = AlertBus.take()
            val (navVersion, nav) = NavBus.snapshot()
            val navDue = navVersion != sentNavVersion || (nav != null && now - lastNavSend >= 2000)
            // Weather: when it changes, and once a minute (so its age stays right on the gauge).
            val (weatherVersion, weather) = WeatherBus.snapshot()
            val weatherDue = weather != null &&
                (weatherVersion != sentWeatherVersion || now - lastWeatherSend >= 60_000)
            // Trip: every 3 s is plenty for distance in tenths of a mile and time in minutes.
            val tripDue = trip != null && now - lastTripSend >= 3000
            // Engine status (coolant, battery): every 3 s while the bike has answered recently.
            val coolant = latestCoolantC?.takeIf { now - latestCoolantAt < ENGINE_STALE_MS }
            val volts = latestVolts?.takeIf { now - latestVoltsAt < ENGINE_STALE_MS }
            val engineDue = (coolant != null || volts != null) && now - lastEngineSend >= ENGINE_SEND_MS
            // Now playing: when the track or play state changes, and every 5 s while something
            // is playing (so the gauge can tell the phone has gone away).
            val (musicVersion, music) = MusicBus.snapshot()
            val musicDue = musicVersion != sentMusicVersion ||
                (music != null && now - lastMusicSend >= MUSIC_KEEPALIVE_MS)
            // Album art: a new picture (or none) restarts the transfer.
            val (artVersion, art) = MusicBus.artSnapshot()
            if (artVersion != sentArtVersion) {
                sentArtVersion = artVersion
                artBytes = art
                artOffset = 0
                artId = (artId + 1) and 0xFFFF
                artPhase = if (art == null) 1 else 2
                artFails = 0
            }
            val ok = when {
                alert != null -> {
                    RelayState.lastAlert = when (alert.type) {
                        Alert.CALL -> "Call: ${alert.text}"
                        Alert.WA_CALL -> "WhatsApp call: ${alert.text}"
                        Alert.CLEAR -> "Call ended / answered"
                        else -> "WhatsApp: ${alert.text}"
                    }
                    if (fresh) {
                        sentRpmAt = latestAt
                        link.send(latestRpm, speed, alert, gear)
                    } else {
                        link.send(-1, -1, alert)
                    }
                }
                navDue -> {
                    sentNavVersion = navVersion
                    lastNavSend = now
                    link.sendNav(nav)
                }
                tripDue -> {
                    lastTripSend = now
                    link.sendTrip(trip, now)
                }
                engineDue -> {
                    lastEngineSend = now
                    link.sendEngine(coolant, volts)
                }
                musicDue -> {
                    sentMusicVersion = musicVersion
                    lastMusicSend = now
                    musicTimeDue = music != null
                    link.sendMusic(music)
                }
                musicTimeDue -> {
                    musicTimeDue = false
                    link.sendMusicTime(music, SystemClock.elapsedRealtime())
                }
                weatherDue -> {
                    sentWeatherVersion = weatherVersion
                    lastWeatherSend = now
                    link.sendWeather(weather)
                }
                // Only when there is a new reading: the gauge works out how fast the revs are
                // changing from the time between readings, so repeats would confuse it.
                fresh && latestAt != sentRpmAt -> {
                    sentRpmAt = latestAt
                    link.send(latestRpm, speed, gear = gear)
                }
                now - lastTimeOnly >= 1000 -> {
                    lastTimeOnly = now
                    link.send(-1, -1)
                }
                artPhase != 0 -> {
                    val a = artBytes
                    val sent = when {
                        artPhase == 1 -> link.sendArtClear().also { if (it) artPhase = 0 }
                        a == null || !link.artPossible() -> { artPhase = 0; true }
                        artPhase == 2 -> link.sendArtBegin(MusicArt.SIZE, MusicArt.SIZE, artId)
                            .also { if (it) artPhase = 3 }
                        artPhase == 3 -> {
                            val n = minOf(link.artChunkSize(), a.size - artOffset)
                            link.sendArtData(a, artOffset, n).also {
                                if (it) {
                                    artOffset += n
                                    if (artOffset >= a.size) artPhase = 4
                                }
                            }
                        }
                        else -> link.sendArtEnd(artId).also { if (it) artPhase = 0 }
                    }
                    // A refused write (Android is busy) is tried again on the next pass. Only a
                    // long run of them counts as a lost connection.
                    if (sent) { artFails = 0; true } else ++artFails < 30
                }
                else -> true
            }
            if (!ok) {
                link.close()
                RelayState.esp = "Gauge connection lost"
            }
            sleepQuiet(if (artPhase != 0) 8L else 20L)
        }
        link.close()
    }
}

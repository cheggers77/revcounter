package com.example.revrelay

import android.content.SharedPreferences

/**
 * Trip computer: distance, ride time, moving time and max speed, from the same speed the
 * gauge shows (bike OBD or phone GPS). Kept in SharedPreferences so a trip survives the app
 * or relay restarting.
 */
data class TripSnapshot(val miles: Double, val rideMin: Int, val movingMin: Int, val maxMph: Int, val started: Boolean)

class TripComputer(private val prefs: SharedPreferences) {

    companion object {
        const val MOVING_KMH = 5.0            // at or above this counts as moving
        const val NEW_TRIP_AFTER_MS = 2 * 3600_000L  // idle this long => next start is a new trip
        private const val MAX_STEP_MS = 1000L // ignore longer gaps (no speed data in between)
        private const val MAX_PLAUSIBLE_KMH = 260.0
    }

    var distanceKm = 0.0; private set
    var movingMs = 0L; private set
    var startMs = 0L; private set       // first movement of this trip (0 = not started)
    var lastActiveMs = 0L; private set  // last time we were moving
    var maxKmh = 0.0; private set

    private var lastUpdateMs = 0L
    private var prevKmh = -1.0

    init {
        distanceKm = prefs.getFloat("trip_km", 0f).toDouble()
        movingMs = prefs.getLong("trip_moving_ms", 0L)
        startMs = prefs.getLong("trip_start_ms", 0L)
        lastActiveMs = prefs.getLong("trip_active_ms", 0L)
        maxKmh = prefs.getFloat("trip_max_kmh", 0f).toDouble()
    }

    /** Ride time: from the first movement until now (or the last movement, once stopped for good). */
    fun rideMs(now: Long): Long = if (startMs == 0L) 0L else now - startMs

    /** On relay start: begin a new trip if the last ride was long enough ago. */
    fun newTripIfIdle(now: Long): Boolean {
        if (lastActiveMs != 0L && now - lastActiveMs > NEW_TRIP_AFTER_MS) {
            reset()
            return true
        }
        return false
    }

    /**
     * Called regularly (every ~100 ms) with the current speed, or null if there is none.
     * Distance is speed integrated over time; gaps longer than a second are skipped.
     */
    @Synchronized fun update(now: Long, kmh: Double?) {
        val dt = if (lastUpdateMs == 0L) 0L else (now - lastUpdateMs).coerceIn(0L, MAX_STEP_MS)
        lastUpdateMs = now
        if (kmh == null || kmh < 0 || kmh > MAX_PLAUSIBLE_KMH) {
            prevKmh = -1.0
            return
        }
        distanceKm += kmh * dt / 3_600_000.0
        if (kmh >= MOVING_KMH) {
            if (startMs == 0L) startMs = now
            movingMs += dt
            lastActiveMs = now
        }
        // Max speed only counts a speed seen on two consecutive readings, so a single GPS
        // glitch cannot set it.
        if (prevKmh >= 0) maxKmh = maxOf(maxKmh, minOf(prevKmh, kmh))
        prevKmh = kmh
    }

    @Synchronized fun reset() {
        distanceKm = 0.0
        movingMs = 0L
        startMs = 0L
        lastActiveMs = 0L
        maxKmh = 0.0
        prevKmh = -1.0
        save()
    }

    @Synchronized fun save() {
        prefs.edit()
            .putFloat("trip_km", distanceKm.toFloat())
            .putLong("trip_moving_ms", movingMs)
            .putLong("trip_start_ms", startMs)
            .putLong("trip_active_ms", lastActiveMs)
            .putFloat("trip_max_kmh", maxKmh.toFloat())
            .apply()
    }

    /** The values the gauge shows, read together so they are consistent. */
    @Synchronized fun snapshot(now: Long): TripSnapshot = TripSnapshot(
        miles = distanceKm * 0.621371,
        rideMin = (rideMs(now) / 60_000).toInt(),
        movingMin = (movingMs / 60_000).toInt(),
        maxMph = kotlin.math.round(maxKmh * 0.621371).toInt(),
        started = startMs != 0L,
    )

    @Synchronized fun summary(now: Long): String {
        val miles = distanceKm * 0.621371
        return String.format(
            java.util.Locale.UK, "%.1f mi, ride %s, moving %s, max %.0f mph",
            miles, hm(rideMs(now)), hm(movingMs), maxKmh * 0.621371
        )
    }

    private fun hm(ms: Long): String {
        val min = ms / 60_000
        return "%d:%02d".format(min / 60, min % 60)
    }
}

package com.example.revrelay

import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL
import java.util.Locale
import kotlin.math.roundToInt

/** Current weather plus the next few hours, as sent to the gauge (see firmware/src/weather.h). */
data class WeatherInfo(
    val code: Int,            // WMO weather code
    val isDay: Boolean,
    val tempC: Int,
    val feelsC: Int,
    val windMph: Int,
    val gustMph: Int,
    val rainInMin: Int,       // minutes until rain starts (0 = raining now), -1 = dry for 3 h
    val rainProb1h: Int,      // % chance of rain in the next hour
    val rainProb3h: Int,      // highest % chance over the next 3 hours
    val highC: Int,
    val lowC: Int,
    val fetchedAtMs: Long,
) {
    fun summary(): String {
        val rain = when {
            rainInMin == 0 -> "raining now"
            rainInMin > 0 -> "rain in $rainInMin min"
            else -> "dry next 3 h"
        }
        return "${tempC}C (feels $feelsC), ${WeatherCodes.name(code)}, wind $windMph-$gustMph mph, $rain, " +
            "rain chance $rainProb1h% (3 h: $rainProb3h%), high $highC / low $lowC"
    }
}

object WeatherCodes {
    fun name(code: Int) = when (code) {
        0 -> "clear"; 1 -> "mostly clear"; 2 -> "partly cloudy"; 3 -> "overcast"
        45, 48 -> "fog"; in 51..55 -> "drizzle"; 56, 57 -> "freezing drizzle"
        61, 63 -> "rain"; 65 -> "heavy rain"; 66, 67 -> "freezing rain"
        in 71..77 -> "snow"; in 80..82 -> "showers"; 85, 86 -> "snow showers"
        in 95..99 -> "thunderstorm"; else -> "unknown"
    }
}

/** Hands the latest weather from the fetch thread to the gauge link. */
object WeatherBus {
    private var current: WeatherInfo? = null
    private var version = 0

    @Synchronized fun update(w: WeatherInfo?) {
        current = w
        version++
    }

    @Synchronized fun snapshot(): Pair<Int, WeatherInfo?> = version to current
}

/**
 * Fetches weather from Open-Meteo (free, no account or API key). Only an approximate
 * location is sent: latitude/longitude rounded to 2 decimals (about 1 km).
 */
object WeatherClient {
    private const val RAIN_MM = 0.1  // per 15 minutes; less than this counts as dry

    fun fetch(lat: Double, lon: Double): WeatherInfo {
        val url = String.format(
            Locale.ROOT,
            "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f" +
                "&current=temperature_2m,apparent_temperature,weather_code,wind_speed_10m,wind_gusts_10m,is_day" +
                "&minutely_15=precipitation&forecast_minutely_15=12" +
                "&hourly=precipitation_probability&forecast_hours=3" +
                "&daily=temperature_2m_max,temperature_2m_min&forecast_days=1" +
                "&wind_speed_unit=mph&timezone=auto",
            lat, lon
        )
        val conn = URL(url).openConnection() as HttpURLConnection
        conn.connectTimeout = 10_000
        conn.readTimeout = 10_000
        try {
            if (conn.responseCode != 200) throw IllegalStateException("HTTP ${conn.responseCode}")
            val body = conn.inputStream.bufferedReader().use { it.readText() }
            return parse(body)
        } finally {
            conn.disconnect()
        }
    }

    fun parse(json: String): WeatherInfo {
        val root = JSONObject(json)
        val cur = root.getJSONObject("current")

        // Rain timing: first 15-minute slot with measurable rain, over the next 3 hours.
        val precip = root.optJSONObject("minutely_15")?.optJSONArray("precipitation")
        var rainIn = -1
        if (precip != null) {
            for (i in 0 until precip.length()) {
                if (precip.optDouble(i, 0.0) >= RAIN_MM) {
                    rainIn = i * 15
                    break
                }
            }
        }
        val probs = root.optJSONObject("hourly")?.optJSONArray("precipitation_probability")
        val p1 = probs?.optInt(0, 0) ?: 0
        var p3 = 0
        if (probs != null) for (i in 0 until probs.length()) p3 = maxOf(p3, probs.optInt(i, 0))

        val daily = root.optJSONObject("daily")
        val hi = daily?.optJSONArray("temperature_2m_max")?.optDouble(0, Double.NaN)
        val lo = daily?.optJSONArray("temperature_2m_min")?.optDouble(0, Double.NaN)
        val temp = cur.getDouble("temperature_2m")

        return WeatherInfo(
            code = cur.optInt("weather_code", -1),
            isDay = cur.optInt("is_day", 1) == 1,
            tempC = temp.roundToInt(),
            feelsC = cur.optDouble("apparent_temperature", temp).roundToInt(),
            windMph = cur.optDouble("wind_speed_10m", 0.0).roundToInt(),
            gustMph = cur.optDouble("wind_gusts_10m", 0.0).roundToInt(),
            rainInMin = rainIn,
            rainProb1h = p1,
            rainProb3h = p3,
            highC = if (hi == null || hi.isNaN()) temp.roundToInt() else hi.roundToInt(),
            lowC = if (lo == null || lo.isNaN()) temp.roundToInt() else lo.roundToInt(),
            fetchedAtMs = System.currentTimeMillis(),
        )
    }
}

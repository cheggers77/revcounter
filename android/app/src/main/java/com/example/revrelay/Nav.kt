package com.example.revrelay

import java.text.Normalizer

/** One turn-by-turn instruction for the gauge. Codes must match firmware/src/nav.h. */
data class NavInfo(
    val maneuver: Int,
    val exitNum: Int = 0,
    val metres: Int = -1,       // -1 = unknown
    val distText: String = "",  // as Maps shows it, e.g. "0.3 mi"
    val road: String = "",
    val trip: String = "",      // arrival time, time and distance left, e.g. "18 min  8.2 mi  14:32 ETA"
) {
    companion object {
        const val NONE = 0
        const val STRAIGHT = 1
        const val SLIGHT_LEFT = 2
        const val LEFT = 3
        const val SHARP_LEFT = 4
        const val SLIGHT_RIGHT = 5
        const val RIGHT = 6
        const val SHARP_RIGHT = 7
        const val KEEP_LEFT = 8
        const val KEEP_RIGHT = 9
        const val UTURN = 10
        const val ROUNDABOUT = 11
        const val DESTINATION = 12
        const val MERGE = 13
        const val UNKNOWN = 15

        const val DIST_LEN = 8   // must match NAV_DIST_LEN in firmware
        const val ROAD_LEN = 24  // must match NAV_ROAD_LEN in firmware
        const val TRIP_LEN = 30  // must match NAV_TRIP_LEN in firmware

        private val TRIP_SEPARATORS = Regex("""\s*[\u00b7\u2022|\u2013\u2014]\s*""")

        private val CLOCK = Regex("""\b(\d{1,2})[:.](\d{2})\s*([ap])?\.?\s*m?\.?\b""", RegexOption.IGNORE_CASE)
        private val HAS_TIME_LEFT = Regex("""\b\d+\s*(min|mins|hr|hrs|h)\b""", RegexOption.IGNORE_CASE)

        /**
         * The trip line from the notification's sub-text, shown as Maps wrote it: its
         * separators ("·") become two spaces, and the text is reduced to plain ASCII.
         *
         * Maps may only give the arrival time (e.g. "14:32 ETA"). Then the time left is
         * worked out from it and added: "14:32 ETA  18 min". Maps does not give the distance
         * left, so that cannot be shown.
         */
        fun tripText(sub: String?, now: java.time.LocalTime = java.time.LocalTime.now()): String {
            if (sub.isNullOrBlank()) return ""
            val base = sub.split(TRIP_SEPARATORS)
                .map { NavParser.ascii(it) }
                .filter { it.isNotEmpty() }
                .joinToString("  ")
            if (HAS_TIME_LEFT.containsMatchIn(base)) return base.take(TRIP_LEN).trim()
            val left = minutesUntil(base, now) ?: return base.take(TRIP_LEN).trim()
            return "$base  ${formatLeft(left)}".take(TRIP_LEN).trim()
        }

        /** Minutes from [now] to the first clock time in [text], or null if there is none. */
        private fun minutesUntil(text: String, now: java.time.LocalTime): Int? {
            val m = CLOCK.find(text) ?: return null
            val h = m.groupValues[1].toIntOrNull() ?: return null
            val min = m.groupValues[2].toIntOrNull() ?: return null
            if (h > 23 || min > 59) return null
            val nowMin = now.hour * 60 + now.minute
            fun until(hour: Int) = ((hour * 60 + min) - nowMin + 1440) % 1440
            val ampm = m.groupValues[3].lowercase()
            return when {
                ampm == "a" -> if (h > 12) null else until(h % 12)
                ampm == "p" -> if (h > 12) null else until(h % 12 + 12)
                // No am/pm: a 24-hour time, or a 12-hour one with the am/pm left off. Take
                // whichever reading is sooner, since the arrival is always ahead.
                h <= 12 -> minOf(until(h % 12), until(h % 12 + 12))
                else -> until(h)
            }
        }

        private fun formatLeft(minutes: Int): String = when {
            minutes < 1 -> "<1 min"
            minutes < 60 -> "$minutes min"
            else -> "${minutes / 60} hr ${minutes % 60} min"
        }

        fun name(code: Int) = when (code) {
            STRAIGHT -> "straight"; SLIGHT_LEFT -> "slight left"; LEFT -> "left"
            SHARP_LEFT -> "sharp left"; SLIGHT_RIGHT -> "slight right"; RIGHT -> "right"
            SHARP_RIGHT -> "sharp right"; KEEP_LEFT -> "keep left"; KEEP_RIGHT -> "keep right"
            UTURN -> "U-turn"; ROUNDABOUT -> "roundabout"; DESTINATION -> "destination"
            MERGE -> "merge"; NONE -> "none"; else -> "unknown"
        }
    }
}

/** Hands the current route from the notification listener to the relay service. */
object NavBus {
    private var current: NavInfo? = null
    private var version = 0

    @Synchronized fun update(n: NavInfo?) {
        if (n != current) {
            current = n
            version++
        }
    }

    @Synchronized fun snapshot(): Pair<Int, NavInfo?> = version to current
}

/**
 * Parses the text of the Google Maps navigation notification. Maps does not publish this
 * format, so this works from the visible text (English wording) and may need adjusting.
 */
object NavParser {
    // Distance like "0.3 mi", "200 yd", "150 m", "1,2 km", "500 ft". "mi" before "m".
    private val DISTANCE = Regex("""(\d+(?:[.,]\d+)?)\s*(mi|miles?|yd|yards?|ft|feet|km|m|metres?|meters?)\b""",
        RegexOption.IGNORE_CASE)
    private val ORDINAL_EXIT = Regex("""\b(\d+)(?:st|nd|rd|th)\s+exit""", RegexOption.IGNORE_CASE)
    private val WORD_EXIT = Regex("""\b(first|second|third|fourth|fifth|sixth|seventh|eighth)\s+exit""",
        RegexOption.IGNORE_CASE)
    private val WORDS = listOf("first", "second", "third", "fourth", "fifth", "sixth", "seventh", "eighth")
    private val ROAD_AFTER = Regex("""(?i)\b(?:onto|on to|towards|toward|on)\s+(.+)$""")
    private val THEN = Regex("""(?i)\s+then\s+.*$""")
    private val SEPARATORS = " \u00b7\u2022-\u2013\u2014,|:"

    /**
     * @param fields title, text, bigText (subText is ignored: it holds the ETA and trip
     *               distance, which would be mistaken for the turn distance).
     * @return the instruction, or a NavInfo with UNKNOWN if nothing was recognised.
     */
    fun parse(fields: List<String?>): NavInfo {
        val texts = fields.mapNotNull { it?.trim() }.filter { it.isNotEmpty() }
        if (texts.isEmpty()) return NavInfo(NavInfo.UNKNOWN)

        // Distance: first field containing one.
        var metres = -1
        var distText = ""
        var instructionSources = texts
        for (t in texts) {
            val m = DISTANCE.find(t) ?: continue
            metres = toMetres(m.groupValues[1], m.groupValues[2])
            distText = compactDistance(m.groupValues[1], m.groupValues[2])
            // The same field may also hold the instruction ("200 m · Turn left").
            val rest = t.removeRange(m.range).trim { it in SEPARATORS || it.isWhitespace() }
            instructionSources = listOf(rest) + texts.filter { it != t }
            break
        }

        // Instruction: first source that names a maneuver, else the first non-empty one.
        val instruction = instructionSources.firstOrNull { maneuverOf(it) != NavInfo.UNKNOWN }
            ?: instructionSources.firstOrNull { it.isNotBlank() }
            ?: ""
        val maneuver = maneuverOf(instruction)
        val exit = if (maneuver == NavInfo.ROUNDABOUT) exitOf(instruction) else 0
        // "Your destination is on the right" has no road name worth showing.
        val road = if (maneuver == NavInfo.DESTINATION) "" else roadOf(instruction)
        return NavInfo(maneuver, exit, metres, distText, road)
    }

    fun maneuverOf(text: String): Int {
        val t = text.lowercase()
        return when {
            "destination" in t || "arrive" in t || "you have arrived" in t -> NavInfo.DESTINATION
            "roundabout" in t || "rotary" in t || "traffic circle" in t -> NavInfo.ROUNDABOUT
            "u-turn" in t || "u turn" in t || "make a u" in t -> NavInfo.UTURN
            "keep left" in t || "stay left" in t -> NavInfo.KEEP_LEFT
            "keep right" in t || "stay right" in t -> NavInfo.KEEP_RIGHT
            "sharp left" in t -> NavInfo.SHARP_LEFT
            "sharp right" in t -> NavInfo.SHARP_RIGHT
            "slight left" in t || "bear left" in t || "slightly left" in t -> NavInfo.SLIGHT_LEFT
            "slight right" in t || "bear right" in t || "slightly right" in t -> NavInfo.SLIGHT_RIGHT
            "merge" in t -> NavInfo.MERGE
            Regex("""\bleft\b""").containsMatchIn(t) -> NavInfo.LEFT
            Regex("""\bright\b""").containsMatchIn(t) -> NavInfo.RIGHT
            "continue" in t || "straight" in t || t.startsWith("head ") -> NavInfo.STRAIGHT
            else -> NavInfo.UNKNOWN
        }
    }

    private fun exitOf(text: String): Int {
        ORDINAL_EXIT.find(text)?.let { return it.groupValues[1].toIntOrNull() ?: 0 }
        WORD_EXIT.find(text)?.let { return WORDS.indexOf(it.groupValues[1].lowercase()) + 1 }
        return 0
    }

    private fun roadOf(text: String): String {
        val first = THEN.replace(text, "")
        val road = ROAD_AFTER.find(first)?.groupValues?.get(1) ?: return ""
        return ascii(road).take(NavInfo.ROAD_LEN).trim()
    }

    private fun toMetres(num: String, unit: String): Int {
        val v = num.replace(',', '.').toDoubleOrNull() ?: return -1
        val factor = when (unit.lowercase().first()) {
            'k' -> 1000.0
            'y' -> 0.9144
            'f' -> 0.3048
            'm' -> if (unit.lowercase().startsWith("mi")) 1609.344 else 1.0
            else -> 1.0
        }
        return (v * factor).toInt().coerceIn(0, 65534)
    }

    private fun compactDistance(num: String, unit: String): String {
        val u = when (unit.lowercase().first()) {
            'k' -> "km"; 'y' -> "yd"; 'f' -> "ft"
            'm' -> if (unit.lowercase().startsWith("mi")) "mi" else "m"
            else -> unit
        }
        val full = "$num $u"
        return if (full.length <= NavInfo.DIST_LEN) full else "$num$u".take(NavInfo.DIST_LEN)
    }

    fun ascii(s: String): String {
        val noAccents = Normalizer.normalize(s, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "")
        return noAccents.filter { it in ' '..'~' }.replace(Regex("\\s+"), " ").trim()
    }
}

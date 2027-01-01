package com.example.revrelay

import java.text.Normalizer
import kotlin.math.abs

/**
 * What the phone is playing right now. Text is already reduced to what the gauge can show.
 * Only the four constructor fields count for equality; the position is kept separately so that
 * a position that just moves on as the track plays does not look like a change.
 */
data class MusicInfo(
    val title: String,
    val artist: String,
    val playing: Boolean,
    val durationSec: Int = 0,  // 0 = unknown
) {
    /** Position in milliseconds when it was read (-1 = unknown), and when (elapsedRealtime). */
    var posMs: Long = -1
    var atMs: Long = 0

    /** Position at [nowElapsed] (SystemClock.elapsedRealtime), or -1 if unknown. */
    fun positionAt(nowElapsed: Long): Long {
        if (posMs < 0) return -1
        val p = if (playing) posMs + (nowElapsed - atMs) else posMs
        val max = if (durationSec > 0) durationSec * 1000L else Long.MAX_VALUE
        return p.coerceIn(0, max)
    }

    companion object {
        // Must match MUSIC_TITLE_LEN / MUSIC_ARTIST_LEN in firmware/src/music.h.
        const val TITLE_LEN = 40
        const val ARTIST_LEN = 30

        /** Printable ASCII only (the gauge's built-in font), accents dropped, cut to [max]. */
        fun clean(raw: String?, max: Int): String {
            if (raw == null) return ""
            val noAccents = Normalizer.normalize(raw, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "")
            val ascii = noAccents.filter { it in ' '..'~' }.replace(Regex("\\s+"), " ").trim()
            return ascii.take(max).trim()
        }
    }
}

/**
 * Commands from the gauge's touch screen to the music app. The gauge link delivers them; the
 * notification listener, which holds the media sessions, carries them out.
 */
object MusicCommands {
    // Must match CMD_PREV_TRACK / CMD_NEXT_TRACK in firmware/src/rpm_link.h.
    const val PREV_TRACK = 1
    const val NEXT_TRACK = 2

    @Volatile var handler: ((Int) -> Unit)? = null

    fun post(cmd: Int) {
        val h = handler
        if (h == null) {
            RelayState.commands = "swipe received, but notification access is not running"
        } else {
            h(cmd)
        }
    }
}

/** Hands the current track from the notification listener to the gauge link (same process). */
object MusicBus {
    /** A position further than this from where the last one predicted counts as a seek. */
    private const val SEEK_MS = 2500L

    private var current: MusicInfo? = null
    private var version = 0

    private var art: ByteArray? = null
    private var artVersion = 0

    @Synchronized fun update(m: MusicInfo?) {
        val c = current
        if (m == c && !(m != null && c != null && jumped(c, m))) return  // nothing changed
        current = m
        version++
    }

    private fun jumped(old: MusicInfo, new: MusicInfo): Boolean {
        val expected = old.positionAt(new.atMs)
        if (expected < 0 || new.posMs < 0) return (expected < 0) != (new.posMs < 0)
        return abs(expected - new.posMs) > SEEK_MS
    }

    @Synchronized fun snapshot(): Pair<Int, MusicInfo?> = version to current

    /** The album art as 128 x 128 RGB565 (little-endian) bytes, or null for none. */
    @Synchronized fun setArt(bytes: ByteArray?) {
        art = bytes
        artVersion++
    }

    @Synchronized fun artSnapshot(): Pair<Int, ByteArray?> = artVersion to art
}

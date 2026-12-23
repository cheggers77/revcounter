package com.example.revrelay

import java.text.Normalizer

/** What the phone is playing right now. Text is already reduced to what the gauge can show. */
data class MusicInfo(val title: String, val artist: String, val playing: Boolean) {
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

/** Hands the current track from the notification listener to the gauge link (same process). */
object MusicBus {
    private var current: MusicInfo? = null
    private var version = 0

    @Synchronized fun update(m: MusicInfo?) {
        if (m == current) return  // nothing changed, no need to resend
        current = m
        version++
    }

    @Synchronized fun snapshot(): Pair<Int, MusicInfo?> = version to current
}

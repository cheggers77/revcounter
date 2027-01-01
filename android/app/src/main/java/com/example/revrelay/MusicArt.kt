package com.example.revrelay

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import java.util.concurrent.Executors

/**
 * Turns the album art of the current track into a small picture for the gauge: cropped to a
 * square and scaled to SIZE x SIZE, as RGB565 little-endian bytes (row by row).
 *
 * The work runs on its own thread, so the notification listener is not held up. A new picture
 * is only built when the track (or the art that came with it) changes.
 */
object MusicArt {
    /** Must match MUSIC_ART_MAX in firmware/src/music.h. */
    const val SIZE = 128

    private val pool = Executors.newSingleThreadExecutor { r ->
        Thread(r, "music-art").apply { isDaemon = true }
    }
    private var lastKey: String? = null

    /**
     * Called on every metadata change. [key] identifies the track and its art; nothing happens
     * if it is the same as last time. The gauge's art is cleared straight away, then set again
     * once the new picture is ready (or stays clear if the track has none).
     */
    fun submit(ctx: Context, key: String, bitmap: Bitmap?, uri: String?) {
        synchronized(this) {
            if (key == lastKey) return
            lastKey = key
        }
        MusicBus.setArt(null)
        if (bitmap == null && uri == null) return
        val app = ctx.applicationContext
        pool.execute {
            val bytes = try { encode(app, bitmap, uri) } catch (_: Throwable) { null }
            val stillCurrent = synchronized(this) { key == lastKey }
            if (stillCurrent && bytes != null) MusicBus.setArt(bytes)
        }
    }

    /** Nothing is playing: no art. */
    fun clear() {
        val had = synchronized(this) {
            val h = lastKey != null
            lastKey = null
            h
        }
        if (had) MusicBus.setArt(null)
    }

    private fun encode(ctx: Context, bitmap: Bitmap?, uri: String?): ByteArray? {
        val src = bitmap ?: uri?.let { loadUri(ctx, it) } ?: return null
        return toRgb565(src)
    }

    /** Loads a picture from a content / file URI (no network), at about twice SIZE or more. */
    private fun loadUri(ctx: Context, s: String): Bitmap? {
        val u = Uri.parse(s)
        if (u.scheme?.lowercase() !in listOf("content", "file", "android.resource")) return null
        val cr = ctx.contentResolver
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        cr.openInputStream(u)?.use { BitmapFactory.decodeStream(it, null, bounds) }
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
        var sample = 1
        while (bounds.outWidth / (sample * 2) >= SIZE * 2 && bounds.outHeight / (sample * 2) >= SIZE * 2) sample *= 2
        val opts = BitmapFactory.Options().apply { inSampleSize = sample }
        return cr.openInputStream(u)?.use { BitmapFactory.decodeStream(it, null, opts) }
    }

    private fun toRgb565(input: Bitmap): ByteArray? {
        var src = input
        if (src.config == Bitmap.Config.HARDWARE) {
            src = src.copy(Bitmap.Config.ARGB_8888, false) ?: return null
        }
        val side = minOf(src.width, src.height)
        if (side <= 0) return null
        var cur = Bitmap.createBitmap(src, (src.width - side) / 2, (src.height - side) / 2, side, side)
        // Halve while it is at least twice the target, so a big cover is averaged, not skipped.
        while (cur.width >= SIZE * 2) {
            cur = Bitmap.createScaledBitmap(cur, cur.width / 2, cur.height / 2, true)
        }
        if (cur.width != SIZE) cur = Bitmap.createScaledBitmap(cur, SIZE, SIZE, true)

        val px = IntArray(SIZE * SIZE)
        cur.getPixels(px, 0, SIZE, 0, 0, SIZE, SIZE)
        val out = ByteArray(SIZE * SIZE * 2)
        for (i in px.indices) {
            val c = px[i]
            val a = (c ushr 24) and 0xFF
            // Transparent parts blend into the gauge's black background.
            val r = ((c shr 16) and 0xFF) * a / 255
            val g = ((c shr 8) and 0xFF) * a / 255
            val b = (c and 0xFF) * a / 255
            val v = ((r and 0xF8) shl 8) or ((g and 0xFC) shl 3) or (b shr 3)
            out[2 * i] = (v and 0xFF).toByte()
            out[2 * i + 1] = ((v shr 8) and 0xFF).toByte()
        }
        return out
    }
}

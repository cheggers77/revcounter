package com.example.revrelay

import android.app.Notification
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.drawable.Drawable
import android.graphics.drawable.Icon
import android.os.Build
import java.util.concurrent.Executors

/**
 * Google Maps' own turn arrow, taken from its navigation notification (the large picture,
 * or the small status-bar icon if there is none) and turned into a SIZE x SIZE 8-bit mask for
 * the gauge: 0 = background, 255 = arrow. The gauge colours it to suit dark or light mode.
 *
 * Maps updates its notification about once a second while the distance counts down, but the
 * arrow only changes at each turn, so a new mask is only published when it differs.
 */
object NavIcon {
    /** Must match NAV_ICON_MAX in firmware/src/nav.h. */
    const val SIZE = 144

    private val pool = Executors.newSingleThreadExecutor { r ->
        Thread(r, "nav-icon").apply { isDaemon = true }
    }

    private var mask: ByteArray? = null
    private var lastHash = 0
    private var version = 0

    /** What the last arrow looked like, for the Nav debug line in the app. */
    @Volatile var info = "none yet"
        private set

    @Synchronized private fun publish(bytes: ByteArray?) {
        val hash = bytes?.contentHashCode() ?: 0
        if (bytes == null && mask == null) return
        if (bytes != null && mask != null && hash == lastHash) return
        mask = bytes
        lastHash = hash
        version++
    }

    /** The current arrow mask, or null for none, with a version that changes with it. */
    @Synchronized fun snapshot(): Pair<Int, ByteArray?> = version to mask

    /** Called for every update of the Maps navigation notification. */
    fun submit(ctx: Context, n: Notification) {
        val app = ctx.applicationContext
        pool.execute {
            val picked = try { pick(app, n) } catch (_: Throwable) { null }
            if (picked == null) {
                info = "none in the notification"
                publish(null)
                return@execute
            }
            val (what, drawable) = picked
            val bytes = try { toMask(drawable) } catch (_: Throwable) { null }
            if (bytes == null) {
                info = "$what could not be read"
                publish(null)
                return@execute
            }
            val covered = bytes.count { (it.toInt() and 0xFF) > 127 } * 100 / bytes.size
            info = "$what ${drawable.intrinsicWidth}x${drawable.intrinsicHeight}, $covered% arrow"
            publish(bytes)
        }
    }

    /** Navigation ended: no arrow. */
    fun clear() {
        pool.execute { publish(null) }
    }

    private fun pick(ctx: Context, n: Notification): Pair<String, Drawable>? {
        n.getLargeIcon()?.loadDrawable(ctx)?.let { return "large icon" to it }
        @Suppress("DEPRECATION")
        val bmp: Bitmap? = if (Build.VERSION.SDK_INT >= 33) {
            n.extras?.getParcelable(Notification.EXTRA_LARGE_ICON, Bitmap::class.java)
        } else {
            n.extras?.getParcelable(Notification.EXTRA_LARGE_ICON)
        }
        if (bmp != null) return "large bitmap" to Icon.createWithBitmap(bmp).loadDrawable(ctx)!!
        n.smallIcon?.loadDrawable(ctx)?.let { return "small icon" to it }
        return null
    }

    /**
     * Draws the picture into a SIZE x SIZE square (kept in proportion, centred) and keeps, for
     * each pixel, how opaque and how bright it is. Maps draws its arrows in white on a
     * transparent background, which gives a clean mask.
     */
    private fun toMask(d: Drawable): ByteArray? {
        val iw = d.intrinsicWidth.takeIf { it > 0 } ?: SIZE
        val ih = d.intrinsicHeight.takeIf { it > 0 } ?: SIZE
        val scale = minOf(SIZE.toFloat() / iw, SIZE.toFloat() / ih)
        val w = (iw * scale).toInt().coerceIn(1, SIZE)
        val h = (ih * scale).toInt().coerceIn(1, SIZE)
        val bmp = Bitmap.createBitmap(SIZE, SIZE, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bmp)
        val left = (SIZE - w) / 2
        val top = (SIZE - h) / 2
        d.setBounds(left, top, left + w, top + h)
        d.draw(canvas)

        val px = IntArray(SIZE * SIZE)
        bmp.getPixels(px, 0, SIZE, 0, 0, SIZE, SIZE)
        val out = ByteArray(SIZE * SIZE)
        for (i in px.indices) {
            val c = px[i]
            val a = (c ushr 24) and 0xFF
            val bright = maxOf((c shr 16) and 0xFF, (c shr 8) and 0xFF, c and 0xFF)
            out[i] = (a * bright / 255).toByte()
        }
        return out
    }
}

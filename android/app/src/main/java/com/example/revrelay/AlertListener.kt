package com.example.revrelay

import android.app.Notification
import android.app.Person
import android.content.ComponentName
import android.content.Context
import android.media.MediaMetadata
import android.media.session.MediaController
import android.media.session.MediaSessionManager
import android.media.session.PlaybackState
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.view.KeyEvent
import android.provider.Settings
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import java.text.Normalizer

/** An alert for the gauge. Types match firmware/src/rpm_link.h. */
data class Alert(val type: Char, val text: String) {
    companion object {
        const val MESSAGE = 'W'   // WhatsApp message
        const val CALL = 'C'      // phone call
        const val WA_CALL = 'V'   // WhatsApp call
        const val CLEAR = 'X'     // call answered / ended
    }
}

/** Hands alerts from the notification listener to the relay service (same process). */
object AlertBus {
    private val queue = ArrayDeque<Alert>()

    @Synchronized fun post(a: Alert) {
        if (queue.size >= 8) queue.removeFirst()
        queue.addLast(a)
    }

    @Synchronized fun take(): Alert? = queue.removeFirstOrNull()
}

object AlertPrefs {
    private const val FILE = "revrelay"
    private const val KEY_WHATSAPP = "whatsapp_alerts"
    private const val KEY_CALLS = "call_alerts"
    private const val KEY_NAV = "nav"
    private const val KEY_MUSIC = "music"

    private fun prefs(ctx: Context) = ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)

    fun whatsAppEnabled(ctx: Context) = prefs(ctx).getBoolean(KEY_WHATSAPP, true)
    fun setWhatsAppEnabled(ctx: Context, on: Boolean) = prefs(ctx).edit().putBoolean(KEY_WHATSAPP, on).apply()

    fun callsEnabled(ctx: Context) = prefs(ctx).getBoolean(KEY_CALLS, true)
    fun setCallsEnabled(ctx: Context, on: Boolean) = prefs(ctx).edit().putBoolean(KEY_CALLS, on).apply()

    fun musicEnabled(ctx: Context) = prefs(ctx).getBoolean(KEY_MUSIC, true)
    fun setMusicEnabled(ctx: Context, on: Boolean) = prefs(ctx).edit().putBoolean(KEY_MUSIC, on).apply()
    fun navEnabled(ctx: Context) = prefs(ctx).getBoolean(KEY_NAV, true)
    fun setNavEnabled(ctx: Context, on: Boolean) = prefs(ctx).edit().putBoolean(KEY_NAV, on).apply()

    /** True if the user has granted this app notification access. */
    fun hasNotificationAccess(ctx: Context): Boolean {
        val enabled = Settings.Secure.getString(ctx.contentResolver, "enabled_notification_listeners")
            ?: return false
        val me = ComponentName(ctx, AlertListener::class.java)
        return enabled.split(":").any { ComponentName.unflattenFromString(it) == me }
    }
}

/**
 * Forwards names only to the gauge:
 *  - the sender of new WhatsApp messages (message text is never read or sent);
 *  - the caller for incoming phone and WhatsApp calls, cleared when answered or ended.
 */
class AlertListener : NotificationListenerService() {

    companion object {
        private const val MAPS = "com.google.android.apps.maps"
        private const val WHATSAPP = "com.whatsapp"
        private val WHATSAPP_PACKAGES = setOf(WHATSAPP, "com.whatsapp.w4b")
        private const val MAX_AGE_MS = 60_000L
        private const val NAME_LEN = 11  // must match ALERT_MAX_LEN in firmware
        private val COUNT_SUFFIX = Regex("""\s*\(\d+\s+\w+\)\s*$""")   // "Dave (2 messages)"
        private val CALL_WORDS = Regex("""(?i)\b(incoming|calling|call|ringing)\b""")
        private val PHONE_NUMBER = Regex("""^[+\d][\d\s().-]{5,}$""")

        /** Reduces a name to what the gauge's built-in font can show: printable ASCII, 11 chars. */
        fun cleanName(raw: String): String {
            val trimmed = raw.trim()
            if (PHONE_NUMBER.matches(trimmed)) {
                // Unknown caller: keep the digits; if too long, keep the end of the number.
                val compact = trimmed.filter { it.isDigit() || it == '+' }
                return if (compact.length <= NAME_LEN) compact else compact.takeLast(NAME_LEN)
            }
            val noAccents = Normalizer.normalize(trimmed, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "")
            val ascii = noAccents.filter { it in ' '..'~' }.replace(Regex("\\s+"), " ").trim()
            return ascii.take(NAME_LEN).trim().ifEmpty { "Unknown" }
        }
    }

    // ---- Now playing (media sessions) -------------------------------------------------
    // Needs no extra permission: notification access lets us read the active media sessions.

    private var sessionManager: MediaSessionManager? = null
    @Volatile private var controllers: List<MediaController> = emptyList()

    private val sessionsListener = MediaSessionManager.OnActiveSessionsChangedListener { list ->
        watchSessions(list.orEmpty())
    }

    private val controllerCallback = object : MediaController.Callback() {
        override fun onMetadataChanged(metadata: MediaMetadata?) = refreshMusic()
        override fun onPlaybackStateChanged(state: PlaybackState?) = refreshMusic()
        override fun onSessionDestroyed() = refreshMusic()
    }

    override fun onListenerConnected() {
        MusicCommands.handler = ::handleMusicCommand
        val me = ComponentName(this, AlertListener::class.java)
        try {
            val mgr = getSystemService(MediaSessionManager::class.java) ?: return
            sessionManager = mgr
            mgr.addOnActiveSessionsChangedListener(sessionsListener, me)
            watchSessions(mgr.getActiveSessions(me))
        } catch (_: SecurityException) {
            // Notification access was revoked while starting; nothing to watch.
        }
    }

    override fun onListenerDisconnected() {
        MusicCommands.handler = null
        try { sessionManager?.removeOnActiveSessionsChangedListener(sessionsListener) } catch (_: Exception) {}
        controllers.forEach { try { it.unregisterCallback(controllerCallback) } catch (_: Exception) {} }
        controllers = emptyList()
        MusicBus.update(null)
        MusicArt.clear()
    }

    private fun watchSessions(list: List<MediaController>) {
        controllers.forEach { try { it.unregisterCallback(controllerCallback) } catch (_: Exception) {} }
        controllers = list
        list.forEach { it.registerCallback(controllerCallback) }
        refreshMusic()
    }

    /**
     * A swipe on the gauge: skip to the previous or next track of the player that is playing
     * (else the first one with a track). Runs on a Bluetooth thread; the controls are safe
     * to call from there.
     */
    private fun handleMusicCommand(cmd: Int) {
        val what = if (cmd == MusicCommands.PREV_TRACK) "previous" else "next"
        val at = java.time.LocalTime.now().withNano(0)
        if (!AlertPrefs.musicEnabled(this)) {
            RelayState.commands = "$at swipe $what ignored: music is switched off in the app"
            return
        }
        // Ask Android for the sessions now rather than trusting the list from the last
        // change: the player may have started since then.
        val list = try {
            sessionManager?.getActiveSessions(ComponentName(this, AlertListener::class.java))
        } catch (_: SecurityException) {
            null
        } ?: controllers
        val pick = list.firstOrNull { c ->
            c.playbackState?.state.let { it == PlaybackState.STATE_PLAYING || it == PlaybackState.STATE_BUFFERING }
        } ?: list.firstOrNull { it.metadata != null }
        if (pick == null) {
            RelayState.commands = "$at swipe $what: no music player found (${list.size} sessions)"
            return
        }
        // Say whether the player accepts skips at all (some apps turn them off, e.g. for ads
        // or on a free plan).
        val actions = pick.playbackState?.actions ?: 0L
        val wanted = if (cmd == MusicCommands.PREV_TRACK) PlaybackState.ACTION_SKIP_TO_PREVIOUS
                     else PlaybackState.ACTION_SKIP_TO_NEXT
        val allowed = if ((actions and wanted) != 0L) "" else " (the player does not list skip as allowed)"
        try {
            // Send it as a media button press (key down, then up), the same as a headphone or
            // car "next" button. Some players, Apple Music among them, ignore the direct skip
            // call but handle button presses. Only if the player refuses the button do we fall
            // back to the direct call, so a track is never skipped twice.
            val key = if (cmd == MusicCommands.PREV_TRACK) KeyEvent.KEYCODE_MEDIA_PREVIOUS
                      else KeyEvent.KEYCODE_MEDIA_NEXT
            val downOk = pick.dispatchMediaButtonEvent(KeyEvent(KeyEvent.ACTION_DOWN, key))
            val upOk = pick.dispatchMediaButtonEvent(KeyEvent(KeyEvent.ACTION_UP, key))
            val how = if (downOk && upOk) {
                "as a button press"
            } else {
                when (cmd) {
                    MusicCommands.PREV_TRACK -> pick.transportControls.skipToPrevious()
                    MusicCommands.NEXT_TRACK -> pick.transportControls.skipToNext()
                }
                "as a skip command (button press refused)"
            }
            RelayState.commands = "$at swipe $what sent to ${pick.packageName} $how$allowed"
        } catch (e: Exception) {
            // The player went away between the swipe and now; nothing to skip.
            RelayState.commands = "$at swipe $what failed: ${e.javaClass.simpleName}"
        }
    }

    /** Picks the player that is playing (else the first one with a track) and publishes it. */
    private fun refreshMusic() {
        if (!AlertPrefs.musicEnabled(this)) {
            MusicBus.update(null)
            MusicArt.clear()
            return
        }
        fun isPlaying(c: MediaController) = c.playbackState?.state.let {
            it == PlaybackState.STATE_PLAYING || it == PlaybackState.STATE_BUFFERING
        }
        val pick = controllers.firstOrNull { isPlaying(it) && it.metadata != null }
            ?: controllers.firstOrNull { it.metadata != null }
        val md = pick?.metadata
        if (pick == null || md == null) {
            MusicBus.update(null)
            MusicArt.clear()
            return
        }
        val rawTitle = md.getString(MediaMetadata.METADATA_KEY_TITLE)
            ?: md.getString(MediaMetadata.METADATA_KEY_DISPLAY_TITLE)
        val rawArtist = md.getString(MediaMetadata.METADATA_KEY_ARTIST)
            ?: md.getString(MediaMetadata.METADATA_KEY_ALBUM_ARTIST)
            ?: md.getString(MediaMetadata.METADATA_KEY_DISPLAY_SUBTITLE)
        if (rawTitle.isNullOrBlank()) {
            MusicBus.update(null)
            MusicArt.clear()
            return
        }
        // A title in a script the gauge's font cannot show comes out empty after cleaning.
        val title = MusicInfo.clean(rawTitle, MusicInfo.TITLE_LEN).ifEmpty { "Unsupported text" }
        val artist = MusicInfo.clean(rawArtist, MusicInfo.ARTIST_LEN)
        // Track length (ms, 0 or less = unknown) and the playback position now.
        val durSec = (md.getLong(MediaMetadata.METADATA_KEY_DURATION) / 1000L)
            .toInt().coerceIn(0, 0xFFFE)
        val info = MusicInfo(title, artist, isPlaying(pick), durSec)
        val st = pick.playbackState
        val nowElapsed = SystemClock.elapsedRealtime()
        if (st != null && st.position >= 0 && durSec > 0) {
            val speed = if (st.playbackSpeed > 0f) st.playbackSpeed else 1f
            val sinceUpdate = (nowElapsed - st.lastPositionUpdateTime).coerceAtLeast(0)
            info.posMs = if (info.playing) st.position + (sinceUpdate * speed).toLong() else st.position
            info.atMs = nowElapsed
        }
        MusicBus.update(info)

        // Album art: a bitmap in the metadata if there is one, else a content / file address.
        val artBitmap = md.getBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART)
            ?: md.getBitmap(MediaMetadata.METADATA_KEY_ART)
            ?: md.getBitmap(MediaMetadata.METADATA_KEY_DISPLAY_ICON)
        val artUri = md.getString(MediaMetadata.METADATA_KEY_ALBUM_ART_URI)
            ?: md.getString(MediaMetadata.METADATA_KEY_ART_URI)
            ?: md.getString(MediaMetadata.METADATA_KEY_DISPLAY_ICON_URI)
        // The key says when the art is new. The bitmap object itself is not used, because an
        // app's metadata is handed over as a fresh copy each time.
        val album = md.getString(MediaMetadata.METADATA_KEY_ALBUM).orEmpty()
        val artKey = "$title|$artist|$album|" +
            (artBitmap?.let { "bmp${it.width}x${it.height}" } ?: artUri ?: "none")
        MusicArt.submit(applicationContext, artKey, artBitmap, artUri)
    }

    // Last seen post time per message notification, to ignore re-posts of the same message.
    private val lastSeen = HashMap<String, Long>()

    // Call notifications currently shown on the gauge.
    private val ringing = HashSet<String>()

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        val n = sbn.notification ?: return
        if ((n.flags and Notification.FLAG_GROUP_SUMMARY) != 0) return

        if (sbn.packageName == MAPS && isNavigation(n)) {
            handleNav(sbn, n)
        } else if (n.category == Notification.CATEGORY_CALL) {
            handleCall(sbn, n)
        } else if (sbn.packageName in WHATSAPP_PACKAGES) {
            handleMessage(sbn, n)
        }
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification) {
        if (ringing.remove(sbn.key)) AlertBus.post(Alert(Alert.CLEAR, ""))
        if (sbn.key == navKey) {
            navKey = null
            NavBus.update(null)  // navigation ended
            NavIcon.clear()
            RelayState.navDebug = "Navigation ended"
        }
    }

    // ---- Google Maps navigation -------------------------------------------------------

    private var navKey: String? = null

    /** The ongoing turn-by-turn notification (not "rate this place" and the like). */
    private fun isNavigation(n: Notification): Boolean =
        n.category == "navigation" || (n.flags and Notification.FLAG_ONGOING_EVENT) != 0

    private fun handleNav(sbn: StatusBarNotification, n: Notification) {
        if (!AlertPrefs.navEnabled(this)) {
            if (navKey != null) {
                NavBus.update(null)
                NavIcon.clear()
            }
            navKey = null
            return
        }
        val ex = n.extras
        val title = ex?.getCharSequence(Notification.EXTRA_TITLE)?.toString()
        val text = ex?.getCharSequence(Notification.EXTRA_TEXT)?.toString()
        val big = ex?.getCharSequence(Notification.EXTRA_BIG_TEXT)?.toString()
        val sub = ex?.getCharSequence(Notification.EXTRA_SUB_TEXT)?.toString()

        val nav = NavParser.parse(listOf(title, text, big)).copy(trip = NavInfo.tripText(sub))
        navKey = sbn.key
        NavBus.update(nav)
        NavIcon.submit(this, n)  // Google's own turn arrow

        // Raw text for the debug line in the app, to fix the parser from real examples.
        RelayState.navDebug = "title=[${title.orEmpty()}] text=[${text.orEmpty()}] " +
            "big=[${big.orEmpty()}] sub=[${sub.orEmpty()}]\n=> ${NavInfo.name(nav.maneuver)}" +
            (if (nav.exitNum > 0) " exit ${nav.exitNum}" else "") +
            ", ${nav.distText.ifEmpty { "?" }} (${nav.metres} m), road=[${nav.road}], trip=[${nav.trip}]" +
            "\narrow: ${NavIcon.info}"  // from the previous update; the new one is still being read
    }

    // ---- calls ------------------------------------------------------------------------

    private fun handleCall(sbn: StatusBarNotification, n: Notification) {
        if (!isIncoming(n)) {
            // Same notification updated to "ongoing" = answered.
            if (ringing.remove(sbn.key)) AlertBus.post(Alert(Alert.CLEAR, ""))
            return
        }
        if (!AlertPrefs.callsEnabled(this)) return
        if (!ringing.add(sbn.key)) return  // already showing this call

        val name = callerName(n.extras) ?: "Unknown"
        val type = if (sbn.packageName in WHATSAPP_PACKAGES) Alert.WA_CALL else Alert.CALL
        AlertBus.post(Alert(type, cleanName(name)))
    }

    /** True while the call is ringing (not yet answered). */
    private fun isIncoming(n: Notification): Boolean {
        if (Build.VERSION.SDK_INT >= 31) {
            val t = n.extras?.getInt(Notification.EXTRA_CALL_TYPE, 0) ?: 0
            if (t != 0) return t == Notification.CallStyle.CALL_TYPE_INCOMING
        }
        // Older dialers: a ringing call uses a full-screen intent; an active call does not.
        return n.fullScreenIntent != null
    }

    /** The caller as shown by the dialer: contact name, or the number if unknown. */
    private fun callerName(extras: Bundle?): String? {
        if (extras == null) return null
        if (Build.VERSION.SDK_INT >= 31) {
            val person = extras.getParcelable(Notification.EXTRA_CALL_PERSON, Person::class.java)
            person?.name?.toString()?.takeIf { it.isNotBlank() }?.let { return it }
        }
        // Some dialers put "Incoming call" in the title and the name in the text.
        val title = extras.getCharSequence(Notification.EXTRA_TITLE)?.toString()?.trim()
        val text = extras.getCharSequence(Notification.EXTRA_TEXT)?.toString()?.trim()
        return listOfNotNull(title, text).firstOrNull { it.isNotBlank() && !CALL_WORDS.containsMatchIn(it) }
            ?: title?.takeIf { it.isNotBlank() }
    }

    // ---- WhatsApp messages ------------------------------------------------------------

    private fun handleMessage(sbn: StatusBarNotification, n: Notification) {
        if (!AlertPrefs.whatsAppEnabled(this)) return
        if ((n.flags and Notification.FLAG_ONGOING_EVENT) != 0) return  // backups, etc.

        val stamp = n.`when`
        if (lastSeen[sbn.key] == stamp) return
        lastSeen[sbn.key] = stamp
        if (lastSeen.size > 200) lastSeen.clear()
        if (System.currentTimeMillis() - stamp > MAX_AGE_MS) return

        val name = latestSender(n.extras) ?: return
        AlertBus.post(Alert(Alert.MESSAGE, cleanName(COUNT_SUFFIX.replace(name, ""))))
    }

    /** The person who sent the newest message; for groups that is the member, not the group. */
    private fun latestSender(extras: Bundle?): String? {
        if (extras == null) return null
        @Suppress("DEPRECATION")
        val messages = extras.getParcelableArray(Notification.EXTRA_MESSAGES)
        val last = messages?.lastOrNull() as? Bundle
        val sender = last?.getCharSequence("sender")?.toString()
        if (!sender.isNullOrBlank()) return sender
        return extras.getCharSequence(Notification.EXTRA_TITLE)?.toString()?.takeIf { it.isNotBlank() }
    }
}

package com.example.revrelay

import android.app.Notification
import android.content.ComponentName
import android.content.Context
import android.os.Bundle
import android.provider.Settings
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import java.text.Normalizer

/** Hands alert names from the notification listener to the relay service (same process). */
object AlertBus {
    private var pending: String? = null

    @Synchronized fun post(name: String) { pending = name }

    @Synchronized fun take(): String? = pending.also { pending = null }
}

object AlertPrefs {
    private const val FILE = "revrelay"
    private const val KEY_WHATSAPP = "whatsapp_alerts"

    fun whatsAppEnabled(ctx: Context): Boolean =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).getBoolean(KEY_WHATSAPP, true)

    fun setWhatsAppEnabled(ctx: Context, on: Boolean) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit().putBoolean(KEY_WHATSAPP, on).apply()
    }

    /** True if the user has granted this app notification access. */
    fun hasNotificationAccess(ctx: Context): Boolean {
        val enabled = Settings.Secure.getString(ctx.contentResolver, "enabled_notification_listeners")
            ?: return false
        val me = ComponentName(ctx, WhatsAppListener::class.java)
        return enabled.split(":").any { ComponentName.unflattenFromString(it) == me }
    }
}

/**
 * Forwards the sender of new WhatsApp messages to the gauge. Only the name is used:
 * message text is never read or sent.
 */
class WhatsAppListener : NotificationListenerService() {

    companion object {
        private val PACKAGES = setOf("com.whatsapp", "com.whatsapp.w4b")
        private const val MAX_AGE_MS = 60_000L
        private val COUNT_SUFFIX = Regex("""\s*\(\d+\s+\w+\)\s*$""")  // "Dave (2 messages)"

        /** Reduces a name to what the gauge's built-in font can show: printable ASCII, 12 chars. */
        fun cleanName(raw: String): String {
            val noAccents = Normalizer.normalize(raw, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "")
            val ascii = noAccents.filter { it in ' '..'~' }.replace(Regex("\\s+"), " ").trim()
            return ascii.take(12).trim().ifEmpty { "Message" }
        }
    }

    // Last seen post time per notification key, to ignore re-posts of the same message.
    private val lastSeen = HashMap<String, Long>()

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        if (sbn.packageName !in PACKAGES) return
        if (!AlertPrefs.whatsAppEnabled(this)) return

        val n = sbn.notification ?: return
        if ((n.flags and Notification.FLAG_GROUP_SUMMARY) != 0) return  // "3 messages from 2 chats"
        if ((n.flags and Notification.FLAG_ONGOING_EVENT) != 0) return  // calls, backups

        val stamp = n.`when`
        if (lastSeen[sbn.key] == stamp) return
        lastSeen[sbn.key] = stamp
        if (lastSeen.size > 200) lastSeen.clear()
        if (System.currentTimeMillis() - stamp > MAX_AGE_MS) return

        val name = latestSender(n.extras) ?: return
        AlertBus.post(cleanName(COUNT_SUFFIX.replace(name, "")))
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

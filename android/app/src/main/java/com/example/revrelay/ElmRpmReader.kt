package com.example.revrelay

/** Talks standard ELM327 AT commands and reads engine RPM (OBD-II Mode 01 PID 0C). */
class ElmRpmReader(private val t: ObdTransport) {

    /** Why init() failed, for the app's status line. */
    var lastError = ""
        private set

    /** What the adapter said in reply to ATZ, e.g. "ELM327 v1.5" (shown in the app). */
    var adapterId = ""
        private set

    fun init(): Boolean {
        // ATZ reset, echo off, linefeeds off, spaces off, headers off, auto protocol.
        for (cmd in listOf("ATZ", "ATE0", "ATL0", "ATS0", "ATH0", "ATSP0")) {
            if (!t.write("$cmd\r")) {
                lastError = "could not send $cmd (connection dropped)"
                return false
            }
            val reply = t.readReply(if (cmd == "ATZ") 4000 else 2000)
            if (cmd == "ATZ") {
                adapterId = reply?.replace(Regex("[\\r\\n]+"), " ")?.replace("ATZ", "")?.trim().orEmpty()
                Thread.sleep(300)  // some clones need a moment after a reset
            } else if (reply == null) {
                lastError = "no reply to $cmd"
                return false
            }
        }
        lastError = ""
        return true
    }

    /** Returns RPM, or null if the bike did not answer with a valid value. */
    fun readRpm(): Int? {
        if (!t.write("010C\r")) return null
        // First request can take several seconds while the adapter searches for the protocol.
        val reply = t.readReply(8000) ?: return null
        return parse(reply)
    }

    /** Returns vehicle speed in km/h (PID 0D), or null if the bike did not answer. */
    fun readSpeedKmh(): Int? {
        if (!t.write("010D\r")) return null
        val reply = t.readReply(4000) ?: return null
        return parseSpeed(reply)
    }

    companion object {
        fun parseSpeed(reply: String): Int? {
            val s = reply.uppercase().filter { it.isLetterOrDigit() }
            val i = s.indexOf("410D")
            if (i < 0 || s.length < i + 6) return null
            return s.substring(i + 4, i + 6).toIntOrNull(16)
        }

        fun parse(reply: String): Int? {
            val s = reply.uppercase().filter { it.isLetterOrDigit() }
            val i = s.indexOf("410C")
            if (i < 0 || s.length < i + 8) return null
            val a = s.substring(i + 4, i + 6).toIntOrNull(16) ?: return null
            val b = s.substring(i + 6, i + 8).toIntOrNull(16) ?: return null
            return (a * 256 + b) / 4
        }
    }
}

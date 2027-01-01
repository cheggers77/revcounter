package com.example.revrelay

/**
 * Talks standard ELM327 AT commands and reads engine RPM (PID 0C) and speed (PID 0D).
 *
 * Written to be gentle with cheap ELM327 clones: it waits for the adapter to be ready after a
 * reset, retries setup commands, and never sends a request until the previous answer (the '>'
 * prompt) has arrived. The caller paces requests (see RelayService).
 */
class ElmRpmReader(private val t: ObdTransport, private val log: (String) -> Unit = {}) {

    /** Why init() failed, for the app's status line. */
    var lastError = ""
        private set

    /** What the adapter said in reply to ATZ / ATI, e.g. "ELM327 v1.5" (shown in the app). */
    var adapterId = ""
        private set

    /** Sends one command and waits for the prompt. Returns the reply text, or null. */
    private fun cmd(c: String, timeoutMs: Long): String? {
        if (!t.write("$c\r")) {
            log("> $c   (send failed)")
            return null
        }
        val reply = t.readReply(timeoutMs)
        log("> $c   < ${reply?.let { clean(it) } ?: "(no reply in ${timeoutMs} ms)"}")
        return reply
    }

    /** Same, retried a few times, for setup commands. */
    private fun cmdRetry(c: String, timeoutMs: Long = 2500, tries: Int = 3): String? {
        repeat(tries) {
            cmd(c, timeoutMs)?.let { return it }
            Thread.sleep(300)
        }
        return null
    }

    /**
     * Waits until the adapter answers. Uses ATI (it only prints the version), not an empty
     * line: on an ELM327 an empty line repeats the previous command, which straight after
     * ATZ would reset the adapter again. Any partly received command is answered with "?",
     * which still ends in a prompt, so this also clears a confused state.
     */
    private fun sync(tries: Int): Boolean {
        repeat(tries) {
            if (cmd("ATI", 1500) != null) return true
            Thread.sleep(300)
        }
        return false
    }

    fun init(): Boolean {
        sync(3)

        // Reset. Clones can take a second or two to come back, and the reply may arrive late.
        val z = cmd("ATZ", 5000)
        adapterId = z?.let { clean(it).replace("ATZ", "").trim() }.orEmpty()
        Thread.sleep(800)
        if (!sync(4)) {
            lastError = "adapter not answering after reset (unplug it for 10 s, then retry)"
            return false
        }

        // Echo off, linefeeds off, spaces off, headers off, adaptive timing, auto protocol.
        for (c in listOf("ATE0", "ATL0", "ATS0", "ATH0")) {
            if (cmdRetry(c) == null) {
                lastError = "no reply to $c"
                return false
            }
        }
        cmdRetry("ATAT1", tries = 1)  // optional; not all clones support it
        if (cmdRetry("ATSP0") == null) {
            lastError = "no reply to ATSP0"
            return false
        }
        if (adapterId.isEmpty() || adapterId.contains("?")) {
            adapterId = cmd("ATI", 2000)?.let { clean(it) }.orEmpty()
        }
        lastError = ""
        return true
    }

    /** True if the adapter itself still answers (used to tell "bike silent" from "adapter hung"). */
    fun adapterAlive(): Boolean = sync(2)

    /** False once an adapter has answered "?" to the request with a trailing 1 (see readRpm). */
    private var tryOneResponse = true

    /** Returns RPM, or null if the bike did not answer with a valid value. */
    fun readRpm(): Int? {
        // The first request can take several seconds while the adapter finds the protocol.
        if (tryOneResponse) {
            // A trailing 1 tells the ELM327 to stop waiting after the first response, which
            // saves its whole reply timeout on every request. Adapters that do not know it
            // answer "?", and then we use the plain request from then on.
            val reply = cmd("010C1", 8000) ?: return null
            val rpm = parse(reply)
            if (rpm != null) return rpm
            if (!reply.contains('?')) return null  // the bike was silent, not a syntax problem
            tryOneResponse = false
            log("adapter does not accept a response count; using plain 010C")
        }
        val reply = cmd("010C", 8000) ?: return null
        return parse(reply)
    }

    /** Returns vehicle speed in km/h (PID 0D), or null if the bike did not answer. */
    fun readSpeedKmh(): Int? {
        val reply = cmd("010D", 4000) ?: return null
        return parseSpeed(reply)
    }

    /** Returns engine coolant temperature in °C (PID 05), or null if the bike did not answer. */
    fun readCoolantC(): Int? {
        val reply = cmd("0105", 4000) ?: return null
        return parseCoolant(reply)
    }

    /** Returns control module voltage in volts (PID 42), or null if the bike did not answer. */
    fun readVoltage(): Double? {
        val reply = cmd("0142", 4000) ?: return null
        return parseVoltage(reply)
    }

    companion object {
        /** One-line version of a reply for the log: no CR/LF runs. */
        fun clean(s: String) = s.replace(Regex("[\\r\\n]+"), " ").trim().take(60)

        /** PID 05: one byte, degrees C = A - 40. */
        fun parseCoolant(reply: String): Int? {
            val s = reply.uppercase().filter { it.isLetterOrDigit() }
            val i = s.indexOf("4105")
            if (i < 0 || s.length < i + 6) return null
            val a = s.substring(i + 4, i + 6).toIntOrNull(16) ?: return null
            return a - 40
        }

        /** PID 42: two bytes, volts = (A * 256 + B) / 1000. */
        fun parseVoltage(reply: String): Double? {
            val s = reply.uppercase().filter { it.isLetterOrDigit() }
            val i = s.indexOf("4142")
            if (i < 0 || s.length < i + 8) return null
            val a = s.substring(i + 4, i + 6).toIntOrNull(16) ?: return null
            val b = s.substring(i + 6, i + 8).toIntOrNull(16) ?: return null
            return (a * 256 + b) / 1000.0
        }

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

package com.example.revrelay

/**
 * Sends one picture to the gauge in pieces (see firmware/src/rpm_link.h): begin, data in
 * order, end; or clear when there is no picture. One message per [step], so the caller can
 * give everything else priority and only call it when the link is otherwise idle.
 *
 * Used for the album art and for Google Maps' turn arrow; [marker] says which.
 */
class ImageTransfer(private val marker: Int, private val width: Int, private val height: Int) {
    private var sentVersion = -1
    private var bytes: ByteArray? = null
    private var phase = 0  // 0 idle, 1 clear, 2 begin, 3 data, 4 end
    private var offset = 0
    private var id = 0
    private var fails = 0

    /** True while there is something left to send. */
    val busy: Boolean get() = phase != 0

    /** After a reconnect: send the current picture (or the clear) again. */
    fun reset() {
        sentVersion = -1
        phase = 0
        fails = 0
    }

    /** A new picture (or none) restarts the transfer. */
    fun update(version: Int, data: ByteArray?) {
        if (version == sentVersion) return
        sentVersion = version
        bytes = data
        offset = 0
        id = (id + 1) and 0xFFFF
        phase = if (data == null) 1 else 2
        fails = 0
    }

    /**
     * Sends the next message. Returns false only when the link looks lost: a refused write
     * (Android is busy) is tried again on the next call, and only a long run of them counts.
     */
    fun step(link: EspLink): Boolean {
        val a = bytes
        val sent = when {
            phase == 1 -> link.sendArtClear(marker).also { if (it) phase = 0 }
            a == null || !link.artPossible() -> { phase = 0; true }
            phase == 2 -> link.sendArtBegin(width, height, id, marker).also { if (it) phase = 3 }
            phase == 3 -> {
                val n = minOf(link.artChunkSize(), a.size - offset)
                link.sendArtData(a, offset, n, marker).also {
                    if (it) {
                        offset += n
                        if (offset >= a.size) phase = 4
                    }
                }
            }
            else -> link.sendArtEnd(id, marker).also { if (it) phase = 0 }
        }
        return if (sent) { fails = 0; true } else ++fails < 30
    }
}

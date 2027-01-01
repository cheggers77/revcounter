package com.example.revrelay

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.os.Build
import android.os.ParcelUuid
import java.util.TimeZone
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** Max alert name characters; 8 header bytes + 1 type byte + 11 = the default 20-byte BLE write. */
const val ALERT_MAX_LEN = 11

/** Alert part of the payload: type byte, then the ASCII name. Empty if no alert. */
private fun alertBytes(a: Alert?): ByteArray {
    if (a == null) return ByteArray(0)
    val name = a.text.toByteArray(Charsets.US_ASCII).take(ALERT_MAX_LEN).toByteArray()
    return byteArrayOf(a.type.code.toByte()) + name
}

/** Connects to the ESP32 gauge (BLE peripheral) and writes RPM values to it. */
@SuppressLint("MissingPermission")
class EspLink(private val ctx: Context) {
    private var gatt: BluetoothGatt? = null
    private var rpmChar: BluetoothGattCharacteristic? = null
    private var servicesLatch = CountDownLatch(1)

    @Volatile var connected = false
        private set
    @Volatile private var servicesOk = false

    /** Negotiated ATT MTU; a write can carry mtu - 3 bytes. */
    @Volatile var mtu = 23
        private set
    private var mtuLatch = CountDownLatch(1)
    private var descLatch = CountDownLatch(1)
    @Volatile private var descStatus = -1

    private companion object {
        const val REQUEST_MTU = 185  // matches BLE_MTU in firmware/src/rpm_link.h
        const val ART_MIN_MTU = 100  // below this, album art is not sent
    }

    object Markers {
        const val ART = 0xF8       // album art, RGB565 (firmware/src/rpm_link.h)
        const val NAV_ICON = 0xF7  // Google Maps' turn arrow, 8-bit mask
    }

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                g.discoverServices()
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                connected = false
                servicesLatch.countDown()
            }
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            servicesOk = status == BluetoothGatt.GATT_SUCCESS
            servicesLatch.countDown()
        }

        // Commands from the gauge (a swipe on its touch screen). Android 13 and later call the
        // first form, older versions the second.
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (c.uuid == Uuids.CMD_CHAR && value.isNotEmpty()) MusicCommands.post(value[0].toInt() and 0xFF)
        }

        @Deprecated("Used before Android 13")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            @Suppress("DEPRECATION")
            val value = c.value
            if (c.uuid == Uuids.CMD_CHAR && value != null && value.isNotEmpty()) {
                MusicCommands.post(value[0].toInt() and 0xFF)
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            descStatus = status
            descLatch.countDown()
        }

        override fun onMtuChanged(g: BluetoothGatt, newMtu: Int, status: Int) {
            if (status == BluetoothGatt.GATT_SUCCESS) mtu = newMtu
            mtuLatch.countDown()
        }
    }

    /** Scans for the gauge by service UUID and connects. Blocking. */
    fun connect(scanTimeoutMs: Long): Boolean {
        close()
        val manager = ctx.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        val scanner = manager.adapter?.bluetoothLeScanner ?: return false

        val found = CountDownLatch(1)
        var device: BluetoothDevice? = null
        val scanCb = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                if (device == null) {
                    device = result.device
                    found.countDown()
                }
            }
        }
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(Uuids.RPM_SERVICE)).build()
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        scanner.startScan(listOf(filter), settings, scanCb)
        val ok = found.await(scanTimeoutMs, TimeUnit.MILLISECONDS)
        scanner.stopScan(scanCb)
        val dev = device
        if (!ok || dev == null) return false

        servicesLatch = CountDownLatch(1)
        servicesOk = false
        val g = dev.connectGatt(ctx, false, callback, BluetoothDevice.TRANSPORT_LE)
        gatt = g
        if (!servicesLatch.await(10, TimeUnit.SECONDS) || !servicesOk) {
            close()
            return false
        }
        val ch = g.getService(Uuids.RPM_SERVICE)?.getCharacteristic(Uuids.RPM_CHAR)
        if (ch == null) {
            close()
            return false
        }
        rpmChar = ch

        // Short connection interval (about 11-15 ms instead of 30-50 ms), so each RPM reading
        // reaches the gauge sooner and more evenly. Costs a little phone battery.
        g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH)

        // Listen for commands from the gauge. A gauge with older firmware has no such
        // characteristic; then swipes simply do nothing. The descriptor write is a GATT
        // operation of its own, so wait for it before the MTU request.
        val cmdChar = g.getService(Uuids.RPM_SERVICE)?.getCharacteristic(Uuids.CMD_CHAR)
        RelayState.commands = if (cmdChar == null) {
            "not available (gauge firmware too old, or toggle the phone's Bluetooth once)"
        } else {
            "subscribing..."
        }
        cmdChar?.let { cmdCh ->
            g.setCharacteristicNotification(cmdCh, true)
            val cccd = cmdCh.getDescriptor(Uuids.CCCD)
            if (cccd != null) {
                descLatch = CountDownLatch(1)
                val started = if (Build.VERSION.SDK_INT >= 33) {
                    g.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) ==
                        BluetoothStatusCodes.SUCCESS
                } else {
                    @Suppress("DEPRECATION")
                    run {
                        cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                        g.writeDescriptor(cccd)
                    }
                }
                val done = started && descLatch.await(2, TimeUnit.SECONDS)
                RelayState.commands = when {
                    !started -> "could not subscribe (Android refused)"
                    !done -> "subscribe timed out"
                    descStatus != BluetoothGatt.GATT_SUCCESS -> "subscribe failed (status $descStatus)"
                    else -> "ready (no swipe yet)"
                }
            } else {
                RelayState.commands = "no subscribe descriptor on the gauge"
            }
        }

        // Ask for a bigger MTU so nav messages carry the full road name. If it fails we
        // keep the default 23 (20-byte writes) and nav road names are cut short.
        mtu = 23
        mtuLatch = CountDownLatch(1)
        if (g.requestMtu(REQUEST_MTU)) mtuLatch.await(3, TimeUnit.SECONDS)

        connected = true
        return true
    }

    /**
     * Sends 8 bytes (write without response), all little-endian:
     *  - RPM as uint16. rpm < 0 sends 0xFFFF, meaning "no bike data, time only".
     *  - speed as uint16: bits 0-11 km/h, bits 12-15 gear (0 = unknown). 0xFFFF = "no speed".
     *  - phone local time as uint32 seconds since 1970 (UTC offset and DST applied).
     */
    fun send(rpm: Int, speedKmh: Int, alert: Alert? = null, gear: Int = 0): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected) return false
        val r = if (rpm < 0) 0xFFFF else rpm.coerceIn(0, 65534)
        // Speed field: bits 0-11 km/h, bits 12-15 gear (0 = unknown). 0xFFFF = no speed.
        val s = if (speedKmh < 0) 0xFFFF
                else (speedKmh.coerceIn(0, 4094)) or (gear.coerceIn(0, 14) shl 12)
        val nowMs = System.currentTimeMillis()
        val local = ((nowMs + TimeZone.getDefault().getOffset(nowMs)) / 1000L).toInt()
        val bytes = byteArrayOf(
            (r and 0xFF).toByte(), ((r shr 8) and 0xFF).toByte(),
            (s and 0xFF).toByte(), ((s shr 8) and 0xFF).toByte(),
            (local and 0xFF).toByte(), ((local shr 8) and 0xFF).toByte(),
            ((local shr 16) and 0xFF).toByte(), ((local ushr 24) and 0xFF).toByte()
        ) + alertBytes(alert)
        return write(g, ch, bytes)
    }

    /**
     * Sends a navigation message (see firmware/src/rpm_link.h): 0xFE 0xFF marker, maneuver,
     * exit, distance in metres (uint16, 0xFFFF unknown), 8-byte distance text, road name.
     * nav == null sends "route ended". The road is cut to fit the negotiated MTU.
     */
    fun sendNav(nav: NavInfo?): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected) return false
        val n = nav ?: NavInfo(NavInfo.NONE)
        val metres = if (n.metres < 0) 0xFFFF else n.metres.coerceIn(0, 65534)
        val dist = ByteArray(NavInfo.DIST_LEN)
        n.distText.toByteArray(Charsets.US_ASCII).take(NavInfo.DIST_LEN).forEachIndexed { i, b -> dist[i] = b }
        val header = byteArrayOf(
            0xFE.toByte(), 0xFF.toByte(),
            n.maneuver.toByte(), n.exitNum.coerceIn(0, 255).toByte(),
            (metres and 0xFF).toByte(), ((metres shr 8) and 0xFF).toByte()
        ) + dist
        val roadRoom = (mtu - 3 - header.size).coerceAtLeast(0)
        val road = n.road.toByteArray(Charsets.US_ASCII).take(minOf(roadRoom, NavInfo.ROAD_LEN)).toByteArray()
        // The trip line goes after the road, behind a 0 byte. Older gauge firmware stops
        // reading the road at the 0 byte, so it simply ignores the trip line.
        val tripRoom = (roadRoom - road.size - 1).coerceAtLeast(0)
        val trip = n.trip.toByteArray(Charsets.US_ASCII).take(minOf(tripRoom, NavInfo.TRIP_LEN)).toByteArray()
        val tail = if (trip.isEmpty()) ByteArray(0) else byteArrayOf(0) + trip
        return write(g, ch, header + road + tail)
    }

    /**
     * Sends a weather message (see firmware/src/rpm_link.h): 0xFD 0xFF marker, WMO code, flags,
     * temperature, feels-like, wind, gusts, minutes to rain, rain chances, high, low, age.
     * 14 bytes, so it fits even the default 20-byte write.
     */
    fun sendWeather(w: WeatherInfo?): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected || w == null) return false
        fun s8(v: Int) = v.coerceIn(-128, 127).toByte()
        fun u8(v: Int) = v.coerceIn(0, 255).toByte()
        val ageMin = ((System.currentTimeMillis() - w.fetchedAtMs) / 60_000).toInt()
        val bytes = byteArrayOf(
            0xFD.toByte(), 0xFF.toByte(),
            u8(w.code), u8((if (w.isDay) 1 else 0) or 2 /* bit1 = valid */),
            s8(w.tempC), s8(w.feelsC), u8(w.windMph), u8(w.gustMph),
            u8(if (w.rainInMin < 0) 255 else w.rainInMin), u8(w.rainProb1h), u8(w.rainProb3h),
            s8(w.highC), s8(w.lowC), u8(ageMin),
        )
        return write(g, ch, bytes)
    }

    /**
     * Sends a trip message (see firmware/src/rpm_link.h): 0xFC 0xFF marker, distance in
     * hundredths of a mile (uint24), ride and moving time in minutes (uint16 each), max mph,
     * flags (bit0 = trip started). 12 bytes.
     */
    fun sendTrip(trip: TripComputer?, now: Long): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected || trip == null) return false
        val t = trip.snapshot(now)
        val d = (t.miles * 100).toLong().coerceIn(0, 0xFFFFFF).toInt()
        val ride = t.rideMin.coerceIn(0, 0xFFFF)
        val moving = t.movingMin.coerceIn(0, 0xFFFF)
        val bytes = byteArrayOf(
            0xFC.toByte(), 0xFF.toByte(),
            (d and 0xFF).toByte(), ((d shr 8) and 0xFF).toByte(), ((d shr 16) and 0xFF).toByte(),
            (ride and 0xFF).toByte(), ((ride shr 8) and 0xFF).toByte(),
            (moving and 0xFF).toByte(), ((moving shr 8) and 0xFF).toByte(),
            t.maxMph.coerceIn(0, 255).toByte(),
            (if (t.started) 1 else 0).toByte(),
            0,
        )
        return write(g, ch, bytes)
    }

    /**
     * Sends an engine status message (see firmware/src/rpm_link.h): 0xFB 0xFF marker, flags
     * (bit0 = coolant valid, bit1 = voltage valid), coolant as degrees C + 40 (uint8), voltage
     * in tenths of a volt (uint16). 6 bytes. A null value is sent as "not valid".
     */
    fun sendEngine(coolantC: Int?, volts: Double?): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected) return false
        val flags = (if (coolantC != null) 1 else 0) or (if (volts != null) 2 else 0)
        val c = ((coolantC ?: 0) + 40).coerceIn(0, 255)
        val dv = Math.round((volts ?: 0.0) * 10).toInt().coerceIn(0, 0xFFFF)
        val bytes = byteArrayOf(
            0xFB.toByte(), 0xFF.toByte(),
            flags.toByte(), c.toByte(),
            (dv and 0xFF).toByte(), ((dv shr 8) and 0xFF).toByte(),
        )
        return write(g, ch, bytes)
    }

    /**
     * Sends the current track (see firmware/src/rpm_link.h): 0xFA 0xFF marker, flags
     * (bit0 = playing, bit1 = a track is present), title, a 0 byte, artist. music == null
     * sends "nothing playing". Text is cut to fit the negotiated MTU.
     */
    fun sendMusic(music: MusicInfo?): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected) return false
        val flags = if (music == null) 0 else (if (music.playing) 1 else 0) or 2
        val header = byteArrayOf(0xFA.toByte(), 0xFF.toByte(), flags.toByte())
        if (music == null) return write(g, ch, header)
        val room = (mtu - 3 - header.size - 1).coerceAtLeast(0)  // minus the separator byte
        val title = music.title.toByteArray(Charsets.US_ASCII).take(minOf(room, MusicInfo.TITLE_LEN)).toByteArray()
        val artist = music.artist.toByteArray(Charsets.US_ASCII)
            .take(minOf(room - title.size, MusicInfo.ARTIST_LEN).coerceAtLeast(0)).toByteArray()
        return write(g, ch, header + title + byteArrayOf(0) + artist)
    }

    /**
     * Sends the track length and position (see firmware/src/rpm_link.h): 0xF9 0xFF marker,
     * length in seconds (uint16), position in seconds (uint16), flags (bit0 playing, bit1 valid),
     * one reserved byte. 8 bytes. Sent right after each music message. With no length or
     * position known, the "valid" flag is off and the gauge shows no progress bar.
     */
    fun sendMusicTime(music: MusicInfo?, nowElapsed: Long): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected || music == null) return false
        val posMs = music.positionAt(nowElapsed)
        val valid = music.durationSec > 0 && posMs >= 0
        val dur = if (valid) music.durationSec.coerceIn(0, 0xFFFE) else 0
        val pos = if (valid) ((posMs + 500) / 1000).toInt().coerceIn(0, 0xFFFE) else 0
        val flags = (if (music.playing) 1 else 0) or (if (valid) 2 else 0)
        val bytes = byteArrayOf(
            0xF9.toByte(), 0xFF.toByte(),
            (dur and 0xFF).toByte(), ((dur shr 8) and 0xFF).toByte(),
            (pos and 0xFF).toByte(), ((pos shr 8) and 0xFF).toByte(),
            flags.toByte(), 0,
        )
        return write(g, ch, bytes)
    }

    // ---- Album art (see firmware/src/rpm_link.h): 0xF8 0xFF marker, then an operation ----

    /** Most pixel bytes one art message can carry with the current MTU (even, at most 176). */
    fun artChunkSize(): Int = ((mtu - 3 - 5).coerceAtMost(176)) and 1.inv()

    /** Art only goes over a link with a raised MTU; with the default one it would take minutes. */
    fun artPossible(): Boolean = mtu >= ART_MIN_MTU

    fun sendArtClear(marker: Int = Markers.ART): Boolean = writeArt(byteArrayOf(marker.toByte(), 0xFF.toByte(), 3))

    fun sendArtBegin(w: Int, h: Int, id: Int, marker: Int = Markers.ART): Boolean = writeArt(
        byteArrayOf(
            marker.toByte(), 0xFF.toByte(), 0, w.toByte(), h.toByte(),
            (id and 0xFF).toByte(), ((id shr 8) and 0xFF).toByte(),
        )
    )

    /** Sends [n] bytes of [data] starting at [offset]; the gauge expects them in order. */
    fun sendArtData(data: ByteArray, offset: Int, n: Int, marker: Int = Markers.ART): Boolean {
        val msg = ByteArray(5 + n)
        msg[0] = marker.toByte(); msg[1] = 0xFF.toByte(); msg[2] = 1
        msg[3] = (offset and 0xFF).toByte(); msg[4] = ((offset shr 8) and 0xFF).toByte()
        System.arraycopy(data, offset, msg, 5, n)
        return writeArt(msg)
    }

    fun sendArtEnd(id: Int, marker: Int = Markers.ART): Boolean = writeArt(
        byteArrayOf(
            marker.toByte(), 0xFF.toByte(), 2,
            (id and 0xFF).toByte(), ((id shr 8) and 0xFF).toByte(),
        )
    )

    private fun writeArt(bytes: ByteArray): Boolean {
        val g = gatt ?: return false
        val ch = rpmChar ?: return false
        if (!connected) return false
        return write(g, ch, bytes)
    }

    private fun write(g: BluetoothGatt, ch: BluetoothGattCharacteristic, bytes: ByteArray): Boolean {
        // Android refuses a write while the previous one is still going out. Since writes now
        // follow each other more closely, wait a moment and try once more before giving up,
        // because a failed write makes the app drop and rebuild the connection.
        if (writeOnce(g, ch, bytes)) return true
        try { Thread.sleep(15) } catch (_: InterruptedException) {}
        return writeOnce(g, ch, bytes)
    }

    private fun writeOnce(g: BluetoothGatt, ch: BluetoothGattCharacteristic, bytes: ByteArray): Boolean {
        val type = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        return if (Build.VERSION.SDK_INT >= 33) {
            g.writeCharacteristic(ch, bytes, type) == BluetoothStatusCodes.SUCCESS
        } else {
            @Suppress("DEPRECATION")
            run {
                ch.writeType = type
                ch.value = bytes
                g.writeCharacteristic(ch)
            }
        }
    }

    fun close() {
        connected = false
        try { gatt?.disconnect() } catch (_: Exception) {}
        try { gatt?.close() } catch (_: Exception) {}
        gatt = null
        rpmChar = null
    }
}

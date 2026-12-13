package com.example.revrelay

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothSocket
import android.bluetooth.BluetoothStatusCodes
import android.content.Context
import android.os.Build
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.util.concurrent.CountDownLatch
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/** A byte pipe to an ELM327-style adapter. */
interface ObdTransport {
    fun open(device: BluetoothDevice): Boolean

    /** Sends text (clears any unread data first). */
    fun write(text: String): Boolean

    /** Reads until the ELM prompt '>' is seen. Returns null on timeout or disconnect. */
    fun readReply(timeoutMs: Long): String?

    fun close()

    /** Why the last open() failed, for the app's status line. Empty if it worked. */
    val lastError: String
}

/** Bluetooth Classic (SPP / RFCOMM). The adapter must be paired in Android settings. */
@SuppressLint("MissingPermission")
class SppTransport : ObdTransport {
    private var socket: BluetoothSocket? = null
    private var input: InputStream? = null
    private var output: OutputStream? = null

    override var lastError = ""
        private set

    /**
     * Cheap ELM327 adapters differ in which RFCOMM connection they accept, so try the same
     * three ways Torque and similar apps do:
     *  1. secure socket by the SPP service UUID (the standard way),
     *  2. insecure socket by UUID (many clones need this; no encryption requested),
     *  3. a direct socket on RFCOMM channel 1 (for adapters with a broken service record).
     */
    override fun open(device: BluetoothDevice): Boolean {
        @Suppress("DEPRECATION")
        try { BluetoothAdapter.getDefaultAdapter()?.cancelDiscovery() } catch (_: Exception) {}

        val attempts: List<Pair<String, () -> BluetoothSocket>> = listOf(
            "secure" to { device.createRfcommSocketToServiceRecord(Uuids.SPP) },
            "insecure" to { device.createInsecureRfcommSocketToServiceRecord(Uuids.SPP) },
            "channel 1" to {
                device.javaClass.getMethod("createRfcommSocket", Int::class.javaPrimitiveType)
                    .invoke(device, 1) as BluetoothSocket
            },
        )
        val errors = ArrayList<String>()
        for ((name, make) in attempts) {
            var s: BluetoothSocket? = null
            try {
                s = make()
                s.connect()
                socket = s
                input = s.inputStream
                output = s.outputStream
                lastError = ""
                return true
            } catch (e: Exception) {
                try { s?.close() } catch (_: Exception) {}
                errors += "$name: ${e.message ?: e.javaClass.simpleName}"
                Thread.sleep(300)  // give the adapter a moment before the next way
            }
        }
        close()
        lastError = errors.joinToString("; ")
        return false
    }

    override fun write(text: String): Boolean {
        return try {
            val inp = input
            while (inp != null && inp.available() > 0) inp.read()
            output?.write(text.toByteArray())
            output?.flush()
            output != null
        } catch (e: IOException) {
            false
        }
    }

    override fun readReply(timeoutMs: Long): String? {
        val inp = input ?: return null
        val sb = StringBuilder()
        val deadline = System.currentTimeMillis() + timeoutMs
        try {
            while (System.currentTimeMillis() < deadline) {
                if (inp.available() > 0) {
                    val c = inp.read()
                    if (c < 0) return null
                    if (c.toChar() == '>') return sb.toString()
                    sb.append(c.toChar())
                } else {
                    Thread.sleep(5)
                }
            }
        } catch (e: IOException) {
            return null
        }
        return null
    }

    override fun close() {
        try { socket?.close() } catch (_: IOException) {}
        socket = null
        input = null
        output = null
    }
}

/**
 * BLE ELM327 adapters expose a vendor UART-style service. Names differ between brands
 * (FFF0/FFF1/FFF2, FFE0/FFE1, 18F0/2AF0/2AF1, ...), so this picks the first non-standard
 * service that has a notifiable characteristic and a writable characteristic.
 */
@SuppressLint("MissingPermission")
class BleObdTransport(private val ctx: Context) : ObdTransport {
    private var gatt: BluetoothGatt? = null
    private var notifyChar: BluetoothGattCharacteristic? = null
    private var writeChar: BluetoothGattCharacteristic? = null

    private val rx = LinkedBlockingQueue<String>()
    private val servicesLatch = CountDownLatch(1)
    private var descLatch = CountDownLatch(1)

    @Volatile private var servicesOk = false
    @Volatile private var connected = false

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                connected = true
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

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            descLatch.countDown()
        }

        // Android 13+
        override fun onCharacteristicChanged(
            g: BluetoothGatt,
            c: BluetoothGattCharacteristic,
            value: ByteArray
        ) {
            rx.offer(String(value))
        }

        // Android 12 and below
        @Deprecated("Deprecated in Java")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            if (Build.VERSION.SDK_INT < 33) {
                @Suppress("DEPRECATION")
                c.value?.let { rx.offer(String(it)) }
            }
        }
    }

    override var lastError = ""
        private set

    override fun open(device: BluetoothDevice): Boolean {
        val g = device.connectGatt(ctx, false, callback, BluetoothDevice.TRANSPORT_LE)
        gatt = g
        if (!servicesLatch.await(10, TimeUnit.SECONDS) || !servicesOk) {
            lastError = "BLE: no connection / services (not a BLE adapter?)"
            close()
            return false
        }

        for (svc in g.services) {
            val id = svc.uuid.toString()
            if (id.startsWith("00001800") || id.startsWith("00001801")) continue
            var n: BluetoothGattCharacteristic? = null
            var w: BluetoothGattCharacteristic? = null
            for (ch in svc.characteristics) {
                val p = ch.properties
                if (n == null && (p and (BluetoothGattCharacteristic.PROPERTY_NOTIFY or
                            BluetoothGattCharacteristic.PROPERTY_INDICATE)) != 0) n = ch
                if (w == null && (p and (BluetoothGattCharacteristic.PROPERTY_WRITE or
                            BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE)) != 0) w = ch
            }
            if (n != null && w != null) {
                notifyChar = n
                writeChar = w
                break
            }
        }
        val nc = notifyChar
        if (nc == null || writeChar == null) {
            lastError = "BLE: no serial-style service found"
            close()
            return false
        }

        g.setCharacteristicNotification(nc, true)
        val cccd = nc.getDescriptor(Uuids.CCCD)
        if (cccd != null) {
            val value = if ((nc.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0)
                BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            else BluetoothGattDescriptor.ENABLE_INDICATION_VALUE
            descLatch = CountDownLatch(1)
            val started = if (Build.VERSION.SDK_INT >= 33) {
                g.writeDescriptor(cccd, value) == BluetoothStatusCodes.SUCCESS
            } else {
                @Suppress("DEPRECATION")
                run {
                    cccd.value = value
                    g.writeDescriptor(cccd)
                }
            }
            if (started) descLatch.await(3, TimeUnit.SECONDS)
        }
        return connected
    }

    override fun write(text: String): Boolean {
        val g = gatt ?: return false
        val wc = writeChar ?: return false
        rx.clear()
        val type = if ((wc.properties and BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0)
            BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        else BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
        val bytes = text.toByteArray()
        return if (Build.VERSION.SDK_INT >= 33) {
            g.writeCharacteristic(wc, bytes, type) == BluetoothStatusCodes.SUCCESS
        } else {
            @Suppress("DEPRECATION")
            run {
                wc.writeType = type
                wc.value = bytes
                g.writeCharacteristic(wc)
            }
        }
    }

    override fun readReply(timeoutMs: Long): String? {
        val sb = StringBuilder()
        val deadline = System.currentTimeMillis() + timeoutMs
        while (connected) {
            val left = deadline - System.currentTimeMillis()
            if (left <= 0) return null
            val chunk = rx.poll(left, TimeUnit.MILLISECONDS) ?: return null
            val end = chunk.indexOf('>')
            if (end >= 0) {
                sb.append(chunk, 0, end)
                return sb.toString()
            }
            sb.append(chunk)
        }
        return null
    }

    override fun close() {
        connected = false
        try { gatt?.disconnect() } catch (_: Exception) {}
        try { gatt?.close() } catch (_: Exception) {}
        gatt = null
    }
}

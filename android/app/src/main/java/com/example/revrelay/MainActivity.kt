package com.example.revrelay

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView

/** Minimal UI: pick the OBD adapter, pick transport, start/stop the relay. */
@SuppressLint("MissingPermission")
class MainActivity : Activity() {

    private val devices = ArrayList<BluetoothDevice>()
    private val labels = ArrayList<String>()
    private lateinit var deviceAdapter: ArrayAdapter<String>
    private lateinit var deviceSpinner: Spinner
    private lateinit var modeSpinner: Spinner
    private lateinit var demoBox: CheckBox
    private lateinit var status: TextView
    private val handler = Handler(Looper.getMainLooper())
    private var scanning = false

    private val modes = listOf("auto", "spp", "ble")
    private val modeLabels = listOf("Auto-detect", "Bluetooth Classic (SPP)", "Bluetooth LE")

    private val poll = object : Runnable {
        override fun run() {
            status.text = buildString {
                append(if (RelayState.running) "Relay: RUNNING\n" else "Relay: stopped\n")
                append("Bike adapter: ${RelayState.obd}\n")
                append("Gauge: ${RelayState.esp}\n")
                append("RPM: ${if (RelayState.rpm >= 0) RelayState.rpm.toString() else "-"}\n")
                val mph = if (RelayState.speedKmh >= 0) (RelayState.speedKmh * 0.621371).toInt().toString() else "-"
                append("Speed: $mph mph\n")
                val access = if (AlertPrefs.hasNotificationAccess(this@MainActivity)) "granted" else "NOT granted"
                append("Notification access: $access\n")
                append("Last alert: ${RelayState.lastAlert.ifEmpty { "-" }}")
            }
            handler.postDelayed(this, 500)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val pad = (16 * resources.displayMetrics.density).toInt()
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, pad, pad, pad)
        }
        fun add(v: android.view.View) = root.addView(
            v, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT
            )
        )

        add(TextView(this).apply { text = "OBD adapter (paired devices, or scan for BLE)" })
        deviceAdapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, labels)
        deviceSpinner = Spinner(this).apply { adapter = deviceAdapter }
        add(deviceSpinner)

        add(Button(this).apply {
            text = "Scan for BLE adapters"
            setOnClickListener { scanBle() }
        })

        add(TextView(this).apply { text = "Adapter connection type" })
        modeSpinner = Spinner(this).apply {
            adapter = ArrayAdapter(
                this@MainActivity, android.R.layout.simple_spinner_dropdown_item, modeLabels
            )
        }
        add(modeSpinner)

        demoBox = CheckBox(this).apply { text = "Demo mode (fake RPM, no bike needed)" }
        add(demoBox)

        add(Button(this).apply {
            text = "Start"
            setOnClickListener { startRelay() }
        })
        add(Button(this).apply {
            text = "Stop"
            setOnClickListener {
                startService(
                    Intent(this@MainActivity, RelayService::class.java)
                        .setAction(RelayService.ACTION_STOP)
                )
            }
        })

        // ---- Alerts (names only) ----
        add(TextView(this).apply {
            text = "\nAlerts on the gauge (names only)"
            textSize = 16f
        })
        add(CheckBox(this).apply {
            text = "WhatsApp messages: show sender"
            isChecked = AlertPrefs.whatsAppEnabled(this@MainActivity)
            setOnCheckedChangeListener { _, on -> AlertPrefs.setWhatsAppEnabled(this@MainActivity, on) }
        })
        add(CheckBox(this).apply {
            text = "Incoming calls (phone and WhatsApp): show caller"
            isChecked = AlertPrefs.callsEnabled(this@MainActivity)
            setOnCheckedChangeListener { _, on -> AlertPrefs.setCallsEnabled(this@MainActivity, on) }
        })
        add(Button(this).apply {
            text = "Grant notification access"
            setOnClickListener {
                startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
            }
        })
        add(Button(this).apply {
            text = "Send test message alert"
            setOnClickListener { AlertBus.post(Alert(Alert.MESSAGE, "Test")) }
        })
        add(Button(this).apply {
            text = "Send test call (clears after 8 s)"
            setOnClickListener {
                AlertBus.post(Alert(Alert.CALL, "Test caller"))
                handler.postDelayed({ AlertBus.post(Alert(Alert.CLEAR, "")) }, 8000)
            }
        })

        status = TextView(this).apply { textSize = 16f; setPadding(0, pad, 0, 0) }
        add(status)
        setContentView(ScrollView(this).apply { addView(root) })

        ensurePermissions()
    }

    override fun onResume() {
        super.onResume()
        loadPaired()
        handler.post(poll)
    }

    override fun onPause() {
        handler.removeCallbacks(poll)
        super.onPause()
    }

    // ---- permissions ----

    private fun neededPermissions(): List<String> {
        val list = ArrayList<String>()
        if (Build.VERSION.SDK_INT >= 31) {
            list += Manifest.permission.BLUETOOTH_CONNECT
            list += Manifest.permission.BLUETOOTH_SCAN
        } else {
            list += Manifest.permission.ACCESS_FINE_LOCATION
        }
        if (Build.VERSION.SDK_INT >= 33) list += Manifest.permission.POST_NOTIFICATIONS
        return list
    }

    private fun hasBtPermissions(): Boolean = neededPermissions().all {
        checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED
    }

    private fun ensurePermissions() {
        val missing = neededPermissions().filter {
            checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED
        }
        if (missing.isNotEmpty()) requestPermissions(missing.toTypedArray(), 1)
    }

    override fun onRequestPermissionsResult(code: Int, perms: Array<out String>, res: IntArray) {
        super.onRequestPermissionsResult(code, perms, res)
        loadPaired()
    }

    // ---- device list ----

    private fun adapter() = (getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter

    private fun addDevice(d: BluetoothDevice) {
        if (devices.any { it.address == d.address }) return
        devices.add(d)
        labels.add("${d.name ?: "Unknown"} (${d.address})")
        deviceAdapter.notifyDataSetChanged()
    }

    private fun loadPaired() {
        if (!hasBtPermissions()) return
        adapter()?.bondedDevices?.forEach { addDevice(it) }
    }

    private fun scanBle() {
        if (!hasBtPermissions()) {
            ensurePermissions()
            return
        }
        if (scanning) return
        val scanner = adapter()?.bluetoothLeScanner ?: return
        val cb = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                if (result.device.name != null) addDevice(result.device)
            }
        }
        scanning = true
        status.text = "Scanning for 8 seconds..."
        scanner.startScan(cb)
        handler.postDelayed({
            scanner.stopScan(cb)
            scanning = false
        }, 8000)
    }

    // ---- start ----

    private fun startRelay() {
        if (!hasBtPermissions()) {
            ensurePermissions()
            return
        }
        val demo = demoBox.isChecked
        val idx = deviceSpinner.selectedItemPosition
        if (!demo && idx < 0) {
            status.text = "Pick an OBD adapter first (pair it in Android settings, or scan)."
            return
        }
        val intent = Intent(this, RelayService::class.java)
            .setAction(RelayService.ACTION_START)
            .putExtra(RelayService.EXTRA_DEMO, demo)
            .putExtra(RelayService.EXTRA_MODE, modes[modeSpinner.selectedItemPosition])
        if (idx >= 0) intent.putExtra(RelayService.EXTRA_ADDR, devices[idx].address)
        startForegroundService(intent)
    }
}

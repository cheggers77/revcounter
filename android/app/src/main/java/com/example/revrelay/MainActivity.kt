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
import kotlin.math.roundToInt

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
                append("Speed: $mph mph (from ${RelayState.speedSource})\n")
                append("Bike speed (OBD): ${RelayState.obdSpeed}\n")
                append("Phone GPS: ${RelayState.gps}\n")
                append("Gear: ${if (RelayState.gear > 0) RelayState.gear.toString() else "-"}, ${RelayState.gearStatus}\n")
                val access = if (AlertPrefs.hasNotificationAccess(this@MainActivity)) "granted" else "NOT granted"
                append("Notification access: $access\n")
                append("Last alert: ${RelayState.lastAlert.ifEmpty { "-" }}\n")
                append("Nav debug: ${RelayState.navDebug.ifEmpty { "- (start Google Maps navigation)" }}")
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

        add(Button(this).apply {
            text = "Reset gear learning (after a sprocket or tyre change)"
            setOnClickListener {
                startService(
                    Intent(this@MainActivity, RelayService::class.java)
                        .setAction(RelayService.ACTION_RESET_GEARS)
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

        // ---- Navigation (Google Maps) ----
        add(TextView(this).apply {
            text = "\nNavigation (Google Maps turn-by-turn)"
            textSize = 16f
        })
        add(CheckBox(this).apply {
            text = "Show Google Maps directions on gauge"
            isChecked = AlertPrefs.navEnabled(this@MainActivity)
            setOnCheckedChangeListener { _, on ->
                AlertPrefs.setNavEnabled(this@MainActivity, on)
                if (!on) NavBus.update(null)
            }
        })
        add(Button(this).apply {
            text = "Test navigation (30 s simulated route)"
            setOnClickListener { runTestRoute() }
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

    // ---- simulated route ----

    private var testRouteRunning = false

    /**
     * Feeds Maps-style notification text through the real parser, so this tests the parser
     * and the gauge display together: a left turn, a roundabout, then the destination.
     */
    private fun runTestRoute() {
        if (testRouteRunning) return
        testRouteRunning = true
        val legs = listOf(
            "Turn left onto High St",
            "At the roundabout, take the 2nd exit onto A34",
            "Your destination is on the right",
        )
        val stepMs = 500L
        val stepsPerLeg = 20   // 10 s per leg, distance counts down 500 m -> 0
        for (i in 0 until legs.size * stepsPerLeg) {
            handler.postDelayed({
                val leg = legs[i / stepsPerLeg]
                val metres = 500 - (i % stepsPerLeg) * 25
                val nav = NavParser.parse(listOf(ukDistance(metres), leg, null))
                NavBus.update(nav)
                RelayState.navDebug = "TEST: ${ukDistance(metres)} | $leg\n=> ${NavInfo.name(nav.maneuver)}" +
                    (if (nav.exitNum > 0) " exit ${nav.exitNum}" else "") + ", road=[${nav.road}]"
            }, i * stepMs)
        }
        handler.postDelayed({
            NavBus.update(null)
            RelayState.navDebug = "TEST: route ended"
            testRouteRunning = false
        }, legs.size * stepsPerLeg * stepMs)
    }

    /** UK-style distance text like Maps uses: yards when close, miles otherwise. */
    private fun ukDistance(metres: Int): String =
        if (metres < 400) "${((metres * 1.0936) / 10).roundToInt() * 10} yd"
        else String.format(java.util.Locale.UK, "%.1f mi", metres / 1609.344)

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

    /** Asked for, but not required: without it there is no GPS speed fallback. */
    private val optionalPermissions = listOf(
        Manifest.permission.ACCESS_FINE_LOCATION,
        Manifest.permission.ACCESS_COARSE_LOCATION,
    )

    private fun ensurePermissions() {
        val missing = (neededPermissions() + optionalPermissions).distinct().filter {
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

package com.buffy.bridge

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import org.json.JSONObject
import java.util.Locale

/**
 * Buffy Bridge - read-only BLE monitor for the ESP32-32E bridge.
 * Main page: battery graphics at the top, then temperatures.
 * Raw data is on the Status page (StatusActivity).
 */
class MainActivity : Activity(), BleClient.Listener {

    private lateinit var ble: BleClient
    private lateinit var connectionView: TextView
    private lateinit var scanBtn: Button

    private lateinit var socGauge: BatteryGaugeView
    private lateinit var houseVolts: TextView
    private lateinit var houseAmps: TextView
    private lateinit var bmsValue: TextView
    private lateinit var chargerValue: TextView
    private lateinit var inverterValue: TextView

    private lateinit var chassisVolts: TextView
    private lateinit var chassisBar: VoltageBarView

    private lateinit var bridgeAmbientTemp: TextView
    private lateinit var roomTemp: TextView
    private lateinit var setpointTemp: TextView

    private lateinit var wifiState: TextView
    private lateinit var pairBtn: Button
    private lateinit var wifiOnBtn: Button
    private lateinit var wifiOffBtn: Button
    private lateinit var wifiMsg: TextView
    private lateinit var statsBtn: Button
    private lateinit var statsState: TextView
    private var bonded = false
    private var wifiOn: Boolean? = null
    private var statsOn: Boolean? = null

    private var settings: AppSettings = AppSettings.defaults()
    private var lastSoc: Float = Float.NaN
    private var lastHouseV: Float = Float.NaN
    private var lastChassisV: Float = Float.NaN

    private val lastJson = HashMap<String, String>()

    private val colorDark = 0xFF263238.toInt()
    private val colorMuted = 0xFF78909C.toInt()
    private val colorBg = 0xFFF2F5F7.toInt()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        ble = BleClient(this, this)

        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(dp(16), dp(20), dp(16), dp(20))
        root.setBackgroundColor(colorBg)

        // Header: title, connection line, Status button
        val header = LinearLayout(this)
        header.orientation = LinearLayout.HORIZONTAL
        header.gravity = Gravity.CENTER_VERTICAL

        val titleCol = LinearLayout(this)
        titleCol.orientation = LinearLayout.VERTICAL
        val title = TextView(this)
        title.text = "Buffy Bridge"
        title.textSize = 24f
        title.setTypeface(null, Typeface.BOLD)
        title.setTextColor(colorDark)
        titleCol.addView(title)
        connectionView = TextView(this)
        connectionView.text = BridgeData.connectionText
        connectionView.textSize = 16f
        connectionView.setTypeface(null, Typeface.BOLD)
        connectionView.setTextColor(0xFF37474F.toInt())
        titleCol.addView(connectionView)
        header.addView(titleCol, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))

        val headerBtns = LinearLayout(this)
        headerBtns.orientation = LinearLayout.HORIZONTAL
        val settingsBtn = Button(this)
        settingsBtn.text = "Settings"
        settingsBtn.setOnClickListener { startActivity(Intent(this, SettingsActivity::class.java)) }
        headerBtns.addView(settingsBtn)
        val statusBtn = Button(this)
        statusBtn.text = "Status"
        statusBtn.setOnClickListener { startActivity(Intent(this, StatusActivity::class.java)) }
        headerBtns.addView(statusBtn)
        header.addView(headerBtns)
        root.addView(header)

        // Connect / disconnect buttons
        val buttons = LinearLayout(this)
        buttons.orientation = LinearLayout.HORIZONTAL
        buttons.setPadding(0, dp(6), 0, 0)

        scanBtn = Button(this)
        scanBtn.text = "Scan and connect"
        scanBtn.setOnClickListener { onConnectClicked() }
        buttons.addView(scanBtn, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))

        val disconnectBtn = Button(this)
        disconnectBtn.text = "Disconnect"
        disconnectBtn.setOnClickListener {
            ble.disconnect()
            onStatus("Disconnected")
        }
        buttons.addView(disconnectBtn, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        root.addView(buttons)

        // 250k CAN stats control (secure: needs a paired phone)
        val statsCard = newCard("250K CAN STATS")
        statsState = TextView(this)
        statsState.text = "Send stats: --"
        statsState.textSize = 20f
        statsState.setTypeface(null, Typeface.BOLD)
        statsState.setTextColor(colorDark)
        statsCard.addView(statsState)
        statsBtn = Button(this)
        statsBtn.text = "Send stats"
        statsBtn.setOnClickListener {
            val want = !(statsOn ?: false)
            ble.writeControl(if (want) "send stats on" else "send stats off")
        }
        statsCard.addView(statsBtn)
        val statsHint = TextView(this)
        statsHint.text = "Turns on 250k CAN data for stats when the bridge is not LIVE. Saved on the bridge."
        statsHint.textSize = 12f
        statsHint.setTextColor(colorMuted)
        statsCard.addView(statsHint)
        root.addView(statsCard)

        // House battery card (graphic)
        val houseCard = newCard("HOUSE BATTERY")
        socGauge = BatteryGaugeView(this)
        houseCard.addView(socGauge, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(130)))

        val houseRow = LinearLayout(this)
        houseRow.orientation = LinearLayout.HORIZONTAL
        houseRow.setPadding(0, dp(4), 0, dp(8))
        houseVolts = addStat(houseRow, "VOLTS", 24f, 1f)
        houseAmps = addStat(houseRow, "AMPS", 24f, 1f)
        houseCard.addView(houseRow)

        val deviceRow = LinearLayout(this)
        deviceRow.orientation = LinearLayout.HORIZONTAL
        bmsValue = addStat(deviceRow, "BMS CHARGER", 15f, 1f)
        chargerValue = addStat(deviceRow, "CHARGER", 15f, 1f)
        inverterValue = addStat(deviceRow, "INVERTER", 15f, 1f)
        houseCard.addView(deviceRow)
        root.addView(houseCard)

        // 12 V chassis battery card (graphic bar)
        val chassisCard = newCard("12 V CHASSIS BATTERY")
        chassisVolts = TextView(this)
        chassisVolts.text = "--"
        chassisVolts.textSize = 32f
        chassisVolts.setTypeface(null, Typeface.BOLD)
        chassisVolts.setTextColor(colorDark)
        chassisVolts.setPadding(0, dp(4), 0, dp(10))
        chassisCard.addView(chassisVolts)
        chassisBar = VoltageBarView(this)
        chassisBar.minValue = 10f
        chassisBar.maxValue = 15f
        chassisCard.addView(chassisBar, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        root.addView(chassisCard)

        // Temperatures card
        val tempCard = newCard("TEMPERATURES")
        val tempRow = LinearLayout(this)
        tempRow.orientation = LinearLayout.HORIZONTAL
        tempRow.setPadding(0, dp(8), 0, 0)
        bridgeAmbientTemp = addStat(tempRow, "BRIDGE AMBIENT", 20f, 1f)
        roomTemp = addStat(tempRow, "ROOM", 20f, 1f)
        setpointTemp = addStat(tempRow, "SETPOINT", 20f, 1f)
        tempCard.addView(tempRow)
        root.addView(tempCard)

        // Wi-Fi control card (secure: needs a paired phone)
        val wifiCard = newCard("WI-FI (SECURE CONTROL)")
        val wifiRow = LinearLayout(this)
        wifiRow.orientation = LinearLayout.HORIZONTAL
        wifiRow.gravity = Gravity.CENTER_VERTICAL
        wifiRow.setPadding(0, dp(6), 0, 0)
        wifiState = TextView(this)
        wifiState.text = "Wi-Fi: --"
        wifiState.textSize = 20f
        wifiState.setTypeface(null, Typeface.BOLD)
        wifiState.setTextColor(colorDark)
        wifiRow.addView(wifiState, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        pairBtn = Button(this)
        pairBtn.text = "Pair"
        pairBtn.setOnClickListener { ble.startBond() }
        wifiRow.addView(pairBtn)
        wifiCard.addView(wifiRow)

        val wifiBtns = LinearLayout(this)
        wifiBtns.orientation = LinearLayout.HORIZONTAL
        wifiOnBtn = Button(this)
        wifiOnBtn.text = "Wi-Fi ON"
        wifiOnBtn.setOnClickListener { ble.writeControl("wifi on") }
        wifiBtns.addView(wifiOnBtn, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        wifiOffBtn = Button(this)
        wifiOffBtn.text = "Wi-Fi OFF"
        wifiOffBtn.setOnClickListener { ble.writeControl("wifi off") }
        wifiBtns.addView(wifiOffBtn, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        wifiCard.addView(wifiBtns)

        wifiMsg = TextView(this)
        wifiMsg.text = "Connect first. Pair needs the 6-digit bridge code (from /settings, default 222333)."
        wifiMsg.textSize = 12f
        wifiMsg.setTextColor(colorMuted)
        wifiMsg.setPadding(0, dp(4), 0, 0)
        wifiCard.addView(wifiMsg)
        root.addView(wifiCard)
        updateWifiButtons()
        showStatsState()

        settings = AppSettings.load(this)
        applySettings()

        val scroll = ScrollView(this)
        scroll.setBackgroundColor(colorBg)
        scroll.addView(root)
        setContentView(scroll)
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun newCard(titleText: String): LinearLayout {
        val card = LinearLayout(this)
        card.orientation = LinearLayout.VERTICAL
        card.setPadding(dp(14), dp(12), dp(14), dp(14))
        val bg = GradientDrawable()
        bg.setColor(Color.WHITE)
        bg.cornerRadius = dp(16).toFloat()
        bg.setStroke(dp(1), 0xFFE0E6EA.toInt())
        card.background = bg
        val lp = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        )
        lp.topMargin = dp(14)
        card.layoutParams = lp
        val t = TextView(this)
        t.text = titleText
        t.textSize = 12f
        t.setTypeface(null, Typeface.BOLD)
        t.setTextColor(colorMuted)
        t.letterSpacing = 0.08f
        card.addView(t)
        return card
    }

    private fun addStat(row: LinearLayout, label: String, valueSp: Float, weight: Float): TextView {
        val col = LinearLayout(this)
        col.orientation = LinearLayout.VERTICAL
        col.setPadding(0, dp(4), dp(6), 0)
        val l = TextView(this)
        l.text = label
        l.textSize = 10f
        l.setTypeface(null, Typeface.BOLD)
        l.setTextColor(0xFF90A4AE.toInt())
        l.letterSpacing = 0.05f
        col.addView(l)
        val v = TextView(this)
        v.text = "--"
        v.textSize = valueSp
        v.setTypeface(null, Typeface.BOLD)
        v.setTextColor(colorDark)
        col.addView(v)
        row.addView(col, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, weight))
        return v
    }

    private fun fmt(pattern: String, vararg args: Any): String = String.format(Locale.US, pattern, *args)

    private fun onConnectClicked() {
        if (!ble.isBluetoothReady) {
            onStatus("Turn on Bluetooth first")
            Toast.makeText(this, "Turn on Bluetooth first", Toast.LENGTH_LONG).show()
            return
        }
        // Runtime permissions exist from Android 6.0 (API 23). On Android 5.x
        // the manifest permissions are granted at install time.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            val needed = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
            } else {
                arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
            }
            val missing = needed.filter {
                checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED
            }
            if (missing.isNotEmpty()) {
                Toast.makeText(this, "Allow Nearby devices / Bluetooth, then tap Scan again", Toast.LENGTH_LONG).show()
                requestPermissions(missing.toTypedArray(), REQ_PERMISSIONS)
                return
            }
            // Android 6 to 11 need Location (GPS) ON to scan BLE.
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                val lm = getSystemService(LOCATION_SERVICE) as android.location.LocationManager
                val on = try {
                    lm.isProviderEnabled(android.location.LocationManager.GPS_PROVIDER) ||
                        lm.isProviderEnabled(android.location.LocationManager.NETWORK_PROVIDER)
                } catch (e: Exception) {
                    true
                }
                if (!on) {
                    onStatus("Turn on Location (GPS) to scan on this Android version")
                    Toast.makeText(this, "Turn on Location (GPS) to scan", Toast.LENGTH_LONG).show()
                    return
                }
            }
        }
        ble.startScan()
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_PERMISSIONS) {
            if (grantResults.isNotEmpty() && grantResults.all { it == PackageManager.PERMISSION_GRANTED }) {
                ble.startScan()
            } else {
                onStatus("Bluetooth permission denied")
                Toast.makeText(this, "Bluetooth permission denied. Allow Nearby devices in app settings.", Toast.LENGTH_LONG).show()
            }
        }
    }

    override fun onStatus(text: String) {
        BridgeData.connectionText = text
        runOnUiThread {
            connectionView.text = text
            if (::scanBtn.isInitialized) {
                scanBtn.text = if (text.startsWith("Scanning")) "Scanning..." else "Scan and connect"
            }
            if (text.contains("not found") || text.contains("Use Location") ||
                text.contains("Bluetooth is OFF") || text.contains("Scan failed") ||
                text.contains("permission") || text.contains("Scan start failed")
            ) {
                Toast.makeText(this, text, Toast.LENGTH_LONG).show()
            }
        }
    }

    override fun onValue(key: String, json: String) {
        BridgeData.put(key, json)
        runOnUiThread {
            if (lastJson[key] == json) return@runOnUiThread
            lastJson[key] = json
            when (key) {
                "battery" -> updateBattery(json)
                "dc" -> updateDc(json)
                "temperature" -> updateTemps(json)
                "status" -> updateStatus(json)
            }
        }
    }

    override fun onBondState(text: String, bonded: Boolean) {
        this.bonded = bonded
        runOnUiThread {
            wifiMsg.text = text
            updateWifiButtons()
            showStatsState()
        }
    }

    override fun onControlResult(text: String) {
        val o = parse(text)
        runOnUiThread {
            if (o != null && o.has("wifiOn")) {
                wifiOn = o.optBoolean("wifiOn", wifiOn ?: true)
                showWifiState()
            }
            if (o != null && o.has("sendStats")) {
                statsOn = o.optBoolean("sendStats", statsOn ?: false)
                showStatsState()
            }
            val ok = o?.optBoolean("ok", false) == true
            val msg = o?.optString("msg", text) ?: text
            wifiMsg.text = (if (ok) "" else "Error: ") + msg
        }
    }

    private fun showWifiState() {
        wifiState.text = when (wifiOn) {
            true -> "Wi-Fi: ON"
            false -> "Wi-Fi: OFF"
            null -> "Wi-Fi: --"
        }
    }

    private fun showStatsState() {
        if (!::statsBtn.isInitialized) return
        statsState.text = when (statsOn) {
            true -> "Send stats: ON"
            false -> "Send stats: OFF"
            null -> "Send stats: --"
        }
        statsBtn.text = when (statsOn) {
            true -> "Send stats: ON (tap for OFF)"
            false -> "Send stats: OFF (tap for ON)"
            null -> "Send stats"
        }
        statsBtn.isEnabled = bonded
    }

    private fun updateWifiButtons() {
        pairBtn.text = if (bonded) "Paired" else "Pair"
        pairBtn.isEnabled = !bonded
        wifiOnBtn.isEnabled = bonded
        wifiOffBtn.isEnabled = bonded
    }

    private fun updateStatus(json: String) {
        val o = parse(json) ?: return
        if (o.has("wifiOn")) {
            wifiOn = o.optBoolean("wifiOn", true)
            showWifiState()
        }
        if (o.has("sendStats")) {
            statsOn = o.optBoolean("sendStats", false)
            showStatsState()
        }
    }

    /** Reload saved range settings and apply them to the battery graphics. */
    private fun applySettings() {
        socGauge.lowLimit = settings.socMin
        socGauge.highLimit = settings.socMax
        chassisBar.lowLimit = settings.chassisMin
        chassisBar.highLimit = settings.chassisMax
        applyBatteryColors()
    }

    private fun applyBatteryColors() {
        if (::houseVolts.isInitialized) {
            houseVolts.setTextColor(valueColor(lastHouseV, !lastHouseV.isNaN() && settings.houseOut(lastHouseV)))
        }
        if (::chassisVolts.isInitialized) {
            chassisVolts.setTextColor(valueColor(lastChassisV, !lastChassisV.isNaN() && settings.chassisOut(lastChassisV)))
        }
    }

    /** Gray = no data, red = out of the range from Settings, dark = normal. */
    private fun valueColor(value: Float, outOfRange: Boolean): Int = when {
        value.isNaN() -> 0xFFB0BEC5.toInt()
        outOfRange -> 0xFFD32F2F.toInt()
        else -> colorDark
    }

    private fun parse(json: String): JSONObject? = try {
        JSONObject(json)
    } catch (e: Exception) {
        null
    }

    private fun updateBattery(json: String) {
        val o = parse(json) ?: return
        val valid = o.optBoolean("valid", false)
        val v = o.optDouble("volts", Double.NaN).toFloat()
        lastChassisV = if (valid && !v.isNaN()) v else Float.NaN
        if (!lastChassisV.isNaN()) {
            chassisVolts.text = fmt("%.1f V", lastChassisV)
            chassisBar.value = lastChassisV
        } else {
            chassisVolts.text = "--"
            chassisBar.value = Float.NaN
        }
        applyBatteryColors()
    }

    private fun updateDc(json: String) {
        val o = parse(json) ?: return

        val soc = o.optJSONObject("soc")
        val socOk = soc?.optBoolean("valid", false) == true
        lastSoc = if (socOk) soc!!.optDouble("percent", Double.NaN).toFloat() else Float.NaN
        socGauge.percent = lastSoc

        val house = o.optJSONObject("houseBattery")
        val houseOk = house?.optBoolean("valid", false) == true
        if (houseOk) {
            lastHouseV = house!!.optDouble("volts", Double.NaN).toFloat()
            houseVolts.text = fmt("%.1f V", house.optDouble("volts", 0.0))
            houseAmps.text = fmt("%.1f A", house.optDouble("amps", 0.0))
        } else {
            lastHouseV = Float.NaN
            houseVolts.text = "--"
            houseAmps.text = "--"
        }
        applyBatteryColors()

        bmsValue.text = voltAmp(o.optJSONObject("bmsCharger"))
        chargerValue.text = voltAmp(o.optJSONObject("charger"))
        inverterValue.text = voltAmp(o.optJSONObject("inverter"))
    }

    private fun voltAmp(o: JSONObject?): String {
        if (o == null || !o.optBoolean("valid", false)) return "--"
        return fmt("%.1f V / %.1f A", o.optDouble("volts", 0.0), o.optDouble("amps", 0.0))
    }

    private fun updateTemps(json: String) {
        val o = parse(json) ?: return

        val ds = o.optJSONObject("ds18b20")
        bridgeAmbientTemp.text = if (ds != null && ds.optBoolean("valid", false)) {
            fmt("%.1f°F", ds.optDouble("tempF", 0.0))
        } else {
            "--"
        }

        val amb = o.optJSONObject("fireflyAmbient")
        roomTemp.text = if (amb != null && amb.optBoolean("valid", false)) {
            fmt("%.1f°F", amb.optDouble("tempF", 0.0))
        } else {
            "--"
        }

        val sp = o.optJSONObject("fireflySetpoint")
        setpointTemp.text = if (sp != null && sp.optBoolean("valid", false)) {
            fmt("%.0f°F", sp.optDouble("tempF", 0.0))
        } else {
            "--"
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        ble.disconnect()
    }

    override fun onResume() {
        super.onResume()
        settings = AppSettings.load(this)
        applySettings()
    }

    override fun onPause() {
        super.onPause()
        ble.stopScan()
    }

    companion object {
        private const val REQ_PERMISSIONS = 42
    }
}

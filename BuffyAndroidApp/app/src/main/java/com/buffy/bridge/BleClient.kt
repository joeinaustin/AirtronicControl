package com.buffy.bridge

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.ParcelUuid
import java.nio.charset.StandardCharsets
import java.util.ArrayDeque
import java.util.UUID

/**
 * BLE GATT client for the Buffy-Bridge-32E.
 * Four open read/notify values plus one secure control characteristic.
 * The control characteristic needs a paired (bonded) phone using the
 * 6-digit BLE pair code from the bridge /settings page.
 *
 * Android allows only ONE GATT operation at a time, so all requests go through
 * a small queue and the next one starts from the callback of the last one.
 */
class BleClient(private val context: Context, private val listener: Listener) {

    interface Listener {
        fun onStatus(text: String)
        fun onValue(key: String, json: String)
        fun onControlResult(text: String)
        fun onBondState(text: String, bonded: Boolean)
    }

    companion object {
        const val DEVICE_NAME = "Buffy-Bridge-32E"
        val SERVICE_UUID: UUID = UUID.fromString("6f1a0001-7d3b-4c2e-9b41-425546465900")
        val STATUS_UUID: UUID = UUID.fromString("6f1a0002-7d3b-4c2e-9b41-425546465900")
        val BATTERY_UUID: UUID = UUID.fromString("6f1a0003-7d3b-4c2e-9b41-425546465900")
        val TEMP_UUID: UUID = UUID.fromString("6f1a0004-7d3b-4c2e-9b41-425546465900")
        val DC_UUID: UUID = UUID.fromString("6f1a0005-7d3b-4c2e-9b41-425546465900")
        val CONTROL_UUID: UUID = UUID.fromString("6f1a0006-7d3b-4c2e-9b41-425546465900")
        private val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

        private val NAMES = mapOf(
            STATUS_UUID to "status",
            BATTERY_UUID to "battery",
            TEMP_UUID to "temperature",
            DC_UUID to "dc"
        )
        private val CHARS = listOf(STATUS_UUID, BATTERY_UUID, TEMP_UUID, DC_UUID)
    }

    private val adapter: BluetoothAdapter? =
        (context.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter

    private var gatt: BluetoothGatt? = null
    private var device: BluetoothDevice? = null
    private var controlChar: BluetoothGattCharacteristic? = null
    private var scanning = false

    // One-at-a-time GATT operation queue. Each op returns true when an async
    // callback will finish it, false when it failed to start (next op runs).
    private val gattQueue = ArrayDeque<() -> Boolean>()
    private var gattBusy = false
    private var opGeneration = 0

    private val handler = Handler(Looper.getMainLooper())
    private val scanTimeout = Runnable {
        if (scanning) {
            stopScan()
            listener.onStatus("$DEVICE_NAME not found in 15 s. Check that the board is powered and Bluetooth is on, then tap Scan again.")
        }
    }

    private val bondReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context, intent: Intent) {
            if (intent.action != BluetoothDevice.ACTION_BOND_STATE_CHANGED) return
            when (intent.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.BOND_NONE)) {
                BluetoothDevice.BOND_BONDED -> {
                    listener.onBondState("Paired with bridge", true)
                    gatt?.let { g ->
                        listener.onStatus("Connected. Reading data ...")
                        startData(g)
                    }
                }
                BluetoothDevice.BOND_BONDING -> listener.onBondState("Pairing... enter the 6-digit bridge code", false)
                else -> listener.onBondState("Not paired. Tap Pair to try again.", false)
            }
        }
    }

    val isBluetoothReady: Boolean
        get() = adapter != null && adapter.isEnabled

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            if (!scanning) return
            val dev = result.device
            val name = try {
                dev.name
            } catch (e: SecurityException) {
                null
            } ?: result.scanRecord?.deviceName
            val hasService = result.scanRecord?.serviceUuids?.contains(ParcelUuid(SERVICE_UUID)) == true
            if (name == DEVICE_NAME || name?.startsWith("Buffy-Bridge") == true || hasService) {
                stopScan()
                listener.onStatus("Found $DEVICE_NAME (${dev.address}). Connecting ...")
                connect(dev)
            }
        }

        override fun onScanFailed(errorCode: Int) {
            scanning = false
            handler.removeCallbacks(scanTimeout)
            val why = when (errorCode) {
                ScanCallback.SCAN_FAILED_ALREADY_STARTED -> "already scanning"
                ScanCallback.SCAN_FAILED_APPLICATION_REGISTRATION_FAILED -> "app registration failed"
                ScanCallback.SCAN_FAILED_INTERNAL_ERROR -> "internal error"
                ScanCallback.SCAN_FAILED_FEATURE_UNSUPPORTED -> "BLE scan not supported"
                else -> "code $errorCode"
            }
            listener.onStatus("Scan failed: $why")
        }
    }

    @SuppressLint("MissingPermission")
    fun startScan() {
        val a = adapter
        if (a == null) {
            listener.onStatus("This phone has no Bluetooth adapter")
            return
        }
        if (!a.isEnabled) {
            listener.onStatus("Bluetooth is OFF. Turn on Bluetooth first.")
            return
        }
        val scanner = try {
            a.bluetoothLeScanner
        } catch (e: SecurityException) {
            null
        }
        if (scanner == null) {
            listener.onStatus("BLE scanner not available (Bluetooth permission?)")
            return
        }
        if (scanning) return
        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()
        scanning = true
        listener.onStatus("Scanning for $DEVICE_NAME ...")
        try {
            // No hardware filter: some phones do not match the service UUID
            // when it sits in the scan response. We match by name in onScanResult.
            scanner.startScan(null, settings, scanCallback)
            handler.removeCallbacks(scanTimeout)
            handler.postDelayed(scanTimeout, 15000)
        } catch (e: SecurityException) {
            scanning = false
            listener.onStatus("Bluetooth scan permission missing")
        } catch (e: Exception) {
            scanning = false
            listener.onStatus("Scan start failed: " + (e.message ?: "unknown"))
        }
    }

    @SuppressLint("MissingPermission")
    fun stopScan() {
        handler.removeCallbacks(scanTimeout)
        if (!scanning) return
        scanning = false
        try {
            adapter?.bluetoothLeScanner?.stopScan(scanCallback)
        } catch (e: SecurityException) {
            // ignore
        }
    }

    @SuppressLint("MissingPermission")
    private fun connect(dev: BluetoothDevice) {
        listener.onStatus("Connecting to ${dev.address} ...")
        try {
            gatt?.close()
            device = dev
            opGeneration++
            gattQueue.clear()
            gattBusy = false
            gatt = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                dev.connectGatt(context, false, gattCallback, BluetoothDevice.TRANSPORT_LE)
            } else {
                // Android 5.x has no transport argument; use the default (LE for BLE devices).
                @Suppress("DEPRECATION")
                dev.connectGatt(context, false, gattCallback)
            }
            try {
                context.registerReceiver(bondReceiver, IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED))
            } catch (e: Exception) {
                // already registered
            }
        } catch (e: SecurityException) {
            listener.onStatus("Connect permission missing")
        }
    }

    @SuppressLint("MissingPermission")
    fun disconnect() {
        stopScan()
        handler.removeCallbacks(refreshRunnable)
        opGeneration++
        gattQueue.clear()
        gattBusy = false
        try {
            gatt?.disconnect()
            gatt?.close()
        } catch (e: SecurityException) {
            // ignore
        }
        gatt = null
        device = null
        controlChar = null
        listener.onStatus("Disconnected")
        listener.onBondState("Not paired", false)
    }

    /** Subscribe to the four data values and read them once. Run after pairing. */
    @SuppressLint("MissingPermission")
    private fun startData(g: BluetoothGatt) {
        val svc = g.getService(SERVICE_UUID) ?: return
        controlChar = svc.getCharacteristic(CONTROL_UUID)
        for (uuid in CHARS) {
            val c = svc.getCharacteristic(uuid) ?: continue
            enqueueOp {
                try {
                    g.setCharacteristicNotification(c, true)
                    val d = c.getDescriptor(CCCD_UUID) ?: return@enqueueOp false
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                        g.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) ==
                            BluetoothGatt.GATT_SUCCESS
                    } else {
                        @Suppress("DEPRECATION")
                        d.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                        @Suppress("DEPRECATION")
                        g.writeDescriptor(d)
                    }
                } catch (e: SecurityException) {
                    false
                }
            }
            enqueueOp {
                try {
                    g.readCharacteristic(c)
                } catch (e: SecurityException) {
                    false
                }
            }
        }
        val ctrl = controlChar
        if (ctrl != null && isBonded) {
            enqueueOp {
                try {
                    g.readCharacteristic(ctrl)
                } catch (e: SecurityException) {
                    false
                }
            }
        }
        handler.removeCallbacks(refreshRunnable)
        handler.postDelayed(refreshRunnable, 1500)
    }

    // Safety net: if a notification is missed, read the four values again.
    private val refreshRunnable = object : Runnable {
        override fun run() {
            val g = gatt
            if (g != null && isBonded && gattQueue.size < 6) {
                val svc = g.getService(SERVICE_UUID)
                if (svc != null) {
                    for (uuid in CHARS) {
                        val c = svc.getCharacteristic(uuid) ?: continue
                        enqueueOp {
                            try {
                                g.readCharacteristic(c)
                            } catch (e: SecurityException) {
                                false
                            }
                        }
                    }
                }
            }
            handler.postDelayed(this, 1500)
        }
    }

    val isBonded: Boolean
        @SuppressLint("MissingPermission")
        get() = try {
            device?.bondState == BluetoothDevice.BOND_BONDED
        } catch (e: SecurityException) {
            false
        }

    private fun enqueueOp(op: () -> Boolean) {
        gattQueue.addLast(op)
        runNextOp()
    }

    @SuppressLint("MissingPermission")
    private fun runNextOp() {
        if (gattBusy) return
        val g = gatt ?: run {
            gattQueue.clear()
            return
        }
        while (gattQueue.isNotEmpty()) {
            val op = gattQueue.removeFirst()
            val started = try {
                op()
            } catch (e: SecurityException) {
                false
            } catch (e: Exception) {
                false
            }
            if (started) {
                gattBusy = true
                return
            }
        }
    }

    private fun opDone() {
        gattBusy = false
        runNextOp()
    }

    /** Ask Android to pair with the bridge. The phone shows the code prompt. */
    @SuppressLint("MissingPermission")
    fun startBond() {
        val dev = device
        if (dev == null) {
            listener.onBondState("Connect first, then pair", false)
            return
        }
        try {
            if (dev.bondState == BluetoothDevice.BOND_BONDED) {
                listener.onBondState("Paired with bridge", true)
                return
            }
            if (dev.bondState == BluetoothDevice.BOND_BONDING) {
                listener.onBondState("Pairing... enter the 6-digit bridge code", false)
                return
            }
            listener.onBondState("Pairing... enter the 6-digit bridge code", false)
            listener.onStatus("Pairing: enter the 6-digit bridge code (default 222333)")
            val ok = dev.createBond()
            if (!ok) {
                listener.onBondState("Pair request failed. Pair in phone Bluetooth settings with code 222333, then tap Pair.", false)
            }
        } catch (e: SecurityException) {
            listener.onBondState("Pairing permission missing", false)
        }
    }

    /**
     * Write a control command on the secure characteristic ("wifi on"/"wifi off").
     * Only works for a paired phone. The reply is read back from the characteristic.
     */
    @SuppressLint("MissingPermission")
    fun writeControl(cmd: String) {
        val g = gatt
        val c = controlChar
        if (g == null || c == null) {
            listener.onControlResult("{\"ok\":false,\"msg\":\"Not connected\"}")
            return
        }
        if (!isBonded) {
            listener.onControlResult("{\"ok\":false,\"msg\":\"Pair with the bridge first\"}")
            return
        }
        enqueueOp {
            val started = try {
                val data = cmd.toByteArray(StandardCharsets.UTF_8)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    g.writeCharacteristic(c, data, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) ==
                        BluetoothGatt.GATT_SUCCESS
                } else {
                    @Suppress("DEPRECATION")
                    c.value = data
                    @Suppress("DEPRECATION")
                    g.writeCharacteristic(c)
                }
            } catch (e: SecurityException) {
                false
            }
            if (!started) listener.onControlResult("{\"ok\":false,\"msg\":\"Write failed to start\"}")
            started
        }
    }

    private val gattCallback = object : BluetoothGattCallback() {

        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                listener.onStatus("Connected; negotiating MTU ...")
                gattBusy = false
                gattQueue.clear()
                val gen = opGeneration
                enqueueOp {
                    if (gen != opGeneration) false else g.requestMtu(512)
                }
                enqueueOp {
                    if (gen != opGeneration) false else g.discoverServices()
                }
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                listener.onStatus("Disconnected (status $status)")
                handler.removeCallbacks(refreshRunnable)
                opGeneration++
                gattQueue.clear()
                gattBusy = false
                g.close()
                if (gatt === g) {
                    gatt = null
                    controlChar = null
                }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            listener.onStatus("MTU $mtu; finding service ...")
            opDone()
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            val svc = g.getService(SERVICE_UUID)
            opDone()
            if (svc == null) {
                listener.onStatus("Buffy service not found")
                return
            }
            controlChar = svc.getCharacteristic(CONTROL_UUID)
            val dev = device
            if (dev != null && dev.bondState == BluetoothDevice.BOND_BONDED) {
                listener.onStatus("Connected. Reading data ...")
                listener.onBondState("Paired with bridge", true)
                startData(g)
            } else {
                // Pair first. Subscriptions are queued after pairing completes so
                // the pairing dialog does not abort the CCCD writes.
                listener.onStatus("Connected. Pairing ... enter the 6-digit bridge code (default 222333)")
                startBond()
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            opDone()
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            if (c.uuid == CONTROL_UUID) {
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    opDone()
                    enqueueOp { g.readCharacteristic(c) }
                } else {
                    if (status == BluetoothGatt.GATT_INSUFFICIENT_AUTHENTICATION ||
                        status == BluetoothGatt.GATT_INSUFFICIENT_ENCRYPTION
                    ) {
                        listener.onControlResult("{\"ok\":false,\"msg\":\"Pair with the bridge first\"}")
                        opDone()
                        startBond()
                    } else {
                        listener.onControlResult("{\"ok\":false,\"msg\":\"Write failed (status $status)\"}")
                        opDone()
                    }
                }
            }
        }

        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(
            g: BluetoothGatt,
            c: BluetoothGattCharacteristic,
            value: ByteArray
        ) {
            deliver(c.uuid, value)
        }

        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            val v = c.value ?: return
            deliver(c.uuid, v)
        }

        @Suppress("DEPRECATION")
        override fun onCharacteristicRead(
            g: BluetoothGatt,
            c: BluetoothGattCharacteristic,
            value: ByteArray,
            status: Int
        ) {
            handleRead(c, value, status)
        }

        @Suppress("DEPRECATION")
        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            val v = c.value
            handleRead(c, v, status)
        }

        private fun handleRead(c: BluetoothGattCharacteristic, value: ByteArray?, status: Int) {
            if (value != null) deliver(c.uuid, value)
            if (c.uuid == CONTROL_UUID && status != BluetoothGatt.GATT_SUCCESS) {
                if (status == BluetoothGatt.GATT_INSUFFICIENT_AUTHENTICATION ||
                    status == BluetoothGatt.GATT_INSUFFICIENT_ENCRYPTION
                ) {
                    opDone()
                    startBond()
                    return
                }
            }
            opDone()
        }

        private fun deliver(uuid: UUID, value: ByteArray) {
            val text = String(value, StandardCharsets.UTF_8)
            if (uuid == CONTROL_UUID) {
                listener.onControlResult(text)
                return
            }
            val key = NAMES[uuid] ?: return
            listener.onValue(key, text)
        }
    }
}

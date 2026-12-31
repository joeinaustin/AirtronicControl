package com.buffy.bridge

import org.json.JSONObject

/** Last BLE values shared between the main screen and the status page. */
object BridgeData {
    private val values = HashMap<String, String>()

    @Volatile
    var connectionText: String = "Not connected"

    fun put(key: String, json: String) {
        synchronized(values) { values[key] = json }
    }

    fun get(key: String): String? = synchronized(values) { values[key] }
}

/** Indent a JSON string for reading. Returns the input on error. */
fun prettyJson(json: String): String {
    return try {
        JSONObject(json).toString(2)
    } catch (e: Exception) {
        json
    }
}

package com.buffy.bridge

import android.content.Context

/**
 * App-only settings saved on the phone (SharedPreferences).
 * Normal range (min..max) for each battery value. Outside the range the value
 * turns red. No value (no data) shows gray.
 */
data class AppSettings(
    val socMin: Float,
    val socMax: Float,
    val houseMin: Float,
    val houseMax: Float,
    val chassisMin: Float,
    val chassisMax: Float
) {
    fun socOut(v: Float): Boolean = v < socMin || v > socMax
    fun houseOut(v: Float): Boolean = v < houseMin || v > houseMax
    fun chassisOut(v: Float): Boolean = v < chassisMin || v > chassisMax

    companion object {
        const val PREFS = "app_settings"
        const val DEFAULT_SOC_MIN = 20f
        const val DEFAULT_SOC_MAX = 100f
        const val DEFAULT_HOUSE_MIN = 44f
        const val DEFAULT_HOUSE_MAX = 60f
        const val DEFAULT_CHASSIS_MIN = 11.8f
        const val DEFAULT_CHASSIS_MAX = 14.8f

        fun defaults() = AppSettings(
            DEFAULT_SOC_MIN, DEFAULT_SOC_MAX,
            DEFAULT_HOUSE_MIN, DEFAULT_HOUSE_MAX,
            DEFAULT_CHASSIS_MIN, DEFAULT_CHASSIS_MAX
        )

        fun load(c: Context): AppSettings {
            val p = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            val d = defaults()
            return AppSettings(
                p.getFloat("socMin", d.socMin),
                p.getFloat("socMax", d.socMax),
                p.getFloat("houseMin", d.houseMin),
                p.getFloat("houseMax", d.houseMax),
                p.getFloat("chassisMin", d.chassisMin),
                p.getFloat("chassisMax", d.chassisMax)
            )
        }

        fun save(c: Context, s: AppSettings) {
            c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
                .putFloat("socMin", s.socMin)
                .putFloat("socMax", s.socMax)
                .putFloat("houseMin", s.houseMin)
                .putFloat("houseMax", s.houseMax)
                .putFloat("chassisMin", s.chassisMin)
                .putFloat("chassisMax", s.chassisMax)
                .apply()
        }

        fun reset(c: Context) {
            save(c, defaults())
        }
    }
}

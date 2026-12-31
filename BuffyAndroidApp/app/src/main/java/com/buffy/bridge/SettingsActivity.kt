package com.buffy.bridge

import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.text.InputType
import android.view.Gravity
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import java.util.Locale

/**
 * App settings: normal range for each battery value.
 * A value outside its range turns red on the main page; no data shows gray.
 * Settings are saved on the phone only (not sent to the bridge).
 */
class SettingsActivity : Activity() {

    private class RangeFields(val low: EditText, val high: EditText)

    private lateinit var soc: RangeFields
    private lateinit var house: RangeFields
    private lateinit var chassis: RangeFields
    private lateinit var msg: TextView

    private val colorDark = 0xFF263238.toInt()
    private val colorMuted = 0xFF78909C.toInt()
    private val colorBg = 0xFFF2F5F7.toInt()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(dp(16), dp(20), dp(16), dp(20))
        root.setBackgroundColor(colorBg)

        val header = LinearLayout(this)
        header.orientation = LinearLayout.HORIZONTAL
        header.gravity = Gravity.CENTER_VERTICAL

        val backBtn = Button(this)
        backBtn.text = "Back"
        backBtn.setOnClickListener { finish() }
        header.addView(backBtn)

        val title = TextView(this)
        title.text = "Battery settings"
        title.textSize = 22f
        title.setTypeface(null, Typeface.BOLD)
        title.setTextColor(colorDark)
        title.setPadding(dp(12), 0, 0, 0)
        header.addView(title)
        root.addView(header)

        val note = TextView(this)
        note.text = "Normal range for each battery value. A value outside its range turns red on the main page. A value with no data shows gray. Saved on this phone only."
        note.textSize = 13f
        note.setTextColor(colorMuted)
        note.setPadding(0, dp(8), 0, dp(4))
        root.addView(note)

        val card = card()
        addSection(card, "House battery charge (SOC %)")
        soc = addRange(card)
        addSection(card, "House battery volts (V)")
        house = addRange(card)
        addSection(card, "12 V chassis battery volts (V)")
        chassis = addRange(card)
        root.addView(card)

        val buttons = LinearLayout(this)
        buttons.orientation = LinearLayout.HORIZONTAL
        buttons.setPadding(0, dp(12), 0, 0)

        val saveBtn = Button(this)
        saveBtn.text = "Save"
        saveBtn.setOnClickListener { saveSettings() }
        buttons.addView(saveBtn, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))

        val resetBtn = Button(this)
        resetBtn.text = "Defaults"
        resetBtn.setOnClickListener { resetSettings() }
        buttons.addView(resetBtn, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        root.addView(buttons)

        msg = TextView(this)
        msg.textSize = 13f
        msg.setTextColor(colorMuted)
        msg.setPadding(0, dp(8), 0, 0)
        root.addView(msg)

        val scroll = ScrollView(this)
        scroll.setBackgroundColor(colorBg)
        scroll.addView(root)
        setContentView(scroll)

        loadIntoFields(AppSettings.load(this))
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun card(): LinearLayout {
        val c = LinearLayout(this)
        c.orientation = LinearLayout.VERTICAL
        c.setPadding(dp(14), dp(12), dp(14), dp(14))
        val bg = GradientDrawable()
        bg.setColor(Color.WHITE)
        bg.cornerRadius = dp(16).toFloat()
        bg.setStroke(dp(1), 0xFFE0E6EA.toInt())
        c.background = bg
        val lp = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        )
        lp.topMargin = dp(10)
        c.layoutParams = lp
        return c
    }

    private fun addSection(card: LinearLayout, text: String) {
        val t = TextView(this)
        t.text = text
        t.textSize = 14f
        t.setTypeface(null, Typeface.BOLD)
        t.setTextColor(colorDark)
        t.setPadding(0, dp(10), 0, dp(2))
        card.addView(t)
    }

    private fun addRange(card: LinearLayout): RangeFields {
        val row = LinearLayout(this)
        row.orientation = LinearLayout.HORIZONTAL

        val loCol = column("Low")
        val lo = numberField()
        loCol.addView(lo)
        row.addView(loCol, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))

        val hiCol = column("High")
        hiCol.setPadding(dp(12), 0, 0, 0)
        val hi = numberField()
        hiCol.addView(hi)
        row.addView(hiCol, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))

        card.addView(row)
        return RangeFields(lo, hi)
    }

    private fun column(label: String): LinearLayout {
        val col = LinearLayout(this)
        col.orientation = LinearLayout.VERTICAL
        val t = TextView(this)
        t.text = label
        t.textSize = 11f
        t.setTextColor(colorMuted)
        col.addView(t)
        return col
    }

    private fun numberField(): EditText {
        val e = EditText(this)
        e.inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
        e.textSize = 16f
        return e
    }

    private fun loadIntoFields(s: AppSettings) {
        setPair(soc, s.socMin, s.socMax)
        setPair(house, s.houseMin, s.houseMax)
        setPair(chassis, s.chassisMin, s.chassisMax)
    }

    private fun setPair(f: RangeFields, lo: Float, hi: Float) {
        f.low.setText(fmt(lo))
        f.high.setText(fmt(hi))
    }

    private fun readPair(f: RangeFields, name: String): Pair<Float, Float>? {
        val a = f.low.text.toString().trim().replace(',', '.').toFloatOrNull()
        val b = f.high.text.toString().trim().replace(',', '.').toFloatOrNull()
        if (a == null || b == null) {
            showError("$name: enter both numbers.")
            return null
        }
        if (a >= b) {
            showError("$name: low must be less than high.")
            return null
        }
        return Pair(a, b)
    }

    private fun showError(text: String) {
        msg.text = text
        msg.setTextColor(0xFFD32F2F.toInt())
    }

    private fun saveSettings() {
        val s = readPair(soc, "House charge") ?: return
        val h = readPair(house, "House volts") ?: return
        val c = readPair(chassis, "12 V chassis") ?: return
        AppSettings.save(this, AppSettings(s.first, s.second, h.first, h.second, c.first, c.second))
        msg.text = "Saved."
        msg.setTextColor(0xFF2E7D32.toInt())
        finish()
    }

    private fun resetSettings() {
        AppSettings.reset(this)
        loadIntoFields(AppSettings.load(this))
        msg.text = "Defaults restored. Tap Save to keep them."
        msg.setTextColor(0xFF2E7D32.toInt())
    }

    private fun fmt(v: Float): String = String.format(Locale.US, "%.1f", v)
}

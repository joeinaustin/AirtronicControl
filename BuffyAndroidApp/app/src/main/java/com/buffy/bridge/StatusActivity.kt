package com.buffy.bridge

import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * Status page: full JSON data from the four BLE characteristics.
 * Updates once per second while the page is open.
 */
class StatusActivity : Activity() {

    private val views = HashMap<String, TextView>()
    private val handler = Handler(Looper.getMainLooper())
    private val refresh = object : Runnable {
        override fun run() {
            render()
            handler.postDelayed(this, 1000)
        }
    }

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
        title.text = "Status details"
        title.textSize = 22f
        title.setTypeface(null, Typeface.BOLD)
        title.setTextColor(0xFF263238.toInt())
        title.setPadding(dp(12), 0, 0, 0)
        header.addView(title)
        root.addView(header)

        val conn = TextView(this)
        conn.text = BridgeData.connectionText
        conn.textSize = 13f
        conn.setTextColor(colorMuted)
        conn.setPadding(0, dp(4), 0, dp(4))
        root.addView(conn)

        for (key in listOf("status", "battery", "temperature", "dc")) {
            val card = LinearLayout(this)
            card.orientation = LinearLayout.VERTICAL
            card.setPadding(dp(12), dp(10), dp(12), dp(12))
            val bg = GradientDrawable()
            bg.setColor(Color.WHITE)
            bg.cornerRadius = dp(14).toFloat()
            bg.setStroke(dp(1), 0xFFE0E6EA.toInt())
            card.background = bg
            val lp = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
            lp.topMargin = dp(12)
            card.layoutParams = lp

            val h = TextView(this)
            h.text = key.uppercase()
            h.textSize = 12f
            h.setTypeface(null, Typeface.BOLD)
            h.setTextColor(colorMuted)
            h.letterSpacing = 0.08f
            card.addView(h)

            val body = TextView(this)
            body.typeface = Typeface.MONOSPACE
            body.textSize = 11f
            body.setTextColor(0xFF37474F.toInt())
            body.text = "(waiting)"
            body.setPadding(0, dp(6), 0, 0)
            card.addView(body)

            views[key] = body
            root.addView(card)
        }

        val scroll = ScrollView(this)
        scroll.setBackgroundColor(colorBg)
        scroll.addView(root)
        setContentView(scroll)
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun render() {
        for ((key, view) in views) {
            val json = BridgeData.get(key) ?: continue
            val pretty = prettyJson(json)
            if (view.text.toString() != pretty) view.text = pretty
        }
    }

    override fun onResume() {
        super.onResume()
        handler.post(refresh)
    }

    override fun onPause() {
        super.onPause()
        handler.removeCallbacks(refresh)
    }
}

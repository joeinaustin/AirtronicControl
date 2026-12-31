package com.buffy.bridge

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.view.View
import kotlin.math.max
import kotlin.math.roundToInt

/** Battery icon filled to a percentage (0-100). NaN shows "--". */
class BatteryGaugeView(context: Context) : View(context) {

    var percent: Float = Float.NaN
        set(value) {
            if (field != value) {
                field = value
                invalidate()
            }
        }

    /** Normal range for the charge %. Outside it the gauge turns red. */
    var lowLimit: Float = Float.NaN
        set(value) {
            if (field != value) {
                field = value
                invalidate()
            }
        }
    var highLimit: Float = Float.NaN
        set(value) {
            if (field != value) {
                field = value
                invalidate()
            }
        }

    private val density = resources.displayMetrics.density
    private fun dp(v: Float): Float = v * density

    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFF263238.toInt()
        style = Paint.Style.STROKE
        strokeWidth = dp(3f)
        strokeJoin = Paint.Join.ROUND
    }
    private val solid = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFF263238.toInt()
    }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val percentPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = dp(44f)
        typeface = Typeface.DEFAULT_BOLD
        color = 0xFF263238.toInt()
        textAlign = Paint.Align.CENTER
    }
    private val labelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = dp(12f)
        color = 0xFF78909C.toInt()
        textAlign = Paint.Align.CENTER
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val w = width.toFloat()
        val h = height.toFloat()
        val noData = percent.isNaN()
        val out = !noData && !lowLimit.isNaN() && !highLimit.isNaN() &&
            (percent < lowLimit || percent > highLimit)
        val gray = 0xFFB0BEC5.toInt()
        val red = 0xFFD32F2F.toInt()
        val dark = 0xFF263238.toInt()
        outline.color = if (noData) gray else dark
        solid.color = if (noData) gray else dark
        percentPaint.color = when {
            noData -> gray
            out -> red
            else -> dark
        }
        labelPaint.color = if (noData || out) gray else 0xFF78909C.toInt()
        val margin = dp(10f)
        val nubW = dp(10f)
        val bodyW = w * 0.46f - nubW - margin
        val bodyH = h * 0.62f
        val bodyLeft = margin
        val bodyTop = (h - bodyH) / 2f
        val bodyRight = bodyLeft + bodyW
        val bodyBottom = bodyTop + bodyH
        val radius = dp(12f)

        // terminal nub
        val nubH = bodyH * 0.42f
        val nubTop = bodyTop + (bodyH - nubH) / 2f
        canvas.drawRoundRect(
            RectF(bodyRight, nubTop, bodyRight + nubW, nubTop + nubH),
            dp(4f), dp(4f), solid
        )

        // body outline
        canvas.drawRoundRect(RectF(bodyLeft, bodyTop, bodyRight, bodyBottom), radius, radius, outline)

        // charge level
        if (!percent.isNaN()) {
            val inset = dp(7f)
            val left = bodyLeft + inset
            val right = bodyRight - inset
            val top = bodyTop + inset
            val bottom = bodyBottom - inset
            val level = (percent / 100f).coerceIn(0f, 1f)
            if (level > 0f) {
                fill.color = when {
                    out -> red
                    percent < 20f -> 0xFFD32F2F.toInt()
                    percent < 50f -> 0xFFF57C00.toInt()
                    else -> 0xFF43A047.toInt()
                }
                val fillW = max((right - left) * level, dp(6f)).coerceAtMost(right - left)
                canvas.drawRoundRect(RectF(left, top, left + fillW, bottom), dp(5f), dp(5f), fill)
            }
        }

        // percent text on the right
        val textCx = (bodyRight + nubW + w) / 2f
        val label = if (percent.isNaN()) "--" else "${percent.roundToInt()}%"
        val textBaseline = (h - percentPaint.descent() - percentPaint.ascent()) / 2f
        canvas.drawText(label, textCx, textBaseline, percentPaint)
        canvas.drawText("CHARGE", textCx, textBaseline + percentPaint.descent() + dp(18f), labelPaint)
    }
}

/** Horizontal bar for a voltage in [minValue, maxValue]. NaN shows an empty bar. */
class VoltageBarView(context: Context) : View(context) {

    var value: Float = Float.NaN
        set(v) {
            if (field != v) {
                field = v
                invalidate()
            }
        }
    var minValue: Float = 10f
    var maxValue: Float = 15f

    /** Normal range for the voltage. Outside it the bar turns red. */
    var lowLimit: Float = Float.NaN
        set(value) {
            if (field != value) {
                field = value
                invalidate()
            }
        }
    var highLimit: Float = Float.NaN
        set(value) {
            if (field != value) {
                field = value
                invalidate()
            }
        }

    private val density = resources.displayMetrics.density
    private fun dp(v: Float): Float = v * density

    private val track = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xFFE3E8EC.toInt() }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val tickPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = dp(11f)
        color = 0xFF90A4AE.toInt()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val w = width.toFloat()
        val barTop = dp(4f)
        val barH = dp(20f)
        val r = barH / 2f
        canvas.drawRoundRect(RectF(0f, barTop, w, barTop + barH), r, r, track)
        if (!value.isNaN()) {
            val out = !lowLimit.isNaN() && !highLimit.isNaN() &&
                (value < lowLimit || value > highLimit)
            val frac = ((value - minValue) / (maxValue - minValue)).coerceIn(0f, 1f)
            if (frac > 0f) {
                fill.color = when {
                    out -> 0xFFD32F2F.toInt()
                    value < 11.8f -> 0xFFD32F2F.toInt()
                    value < 12.3f -> 0xFFF57C00.toInt()
                    else -> 0xFF1E88E5.toInt()
                }
                val fw = max(w * frac, barH).coerceAtMost(w)
                canvas.drawRoundRect(RectF(0f, barTop, fw, barTop + barH), r, r, fill)
            }
        }
        val ty = barTop + barH + dp(16f)
        tickPaint.textAlign = Paint.Align.LEFT
        canvas.drawText("${minValue.roundToInt()} V", 0f, ty, tickPaint)
        tickPaint.textAlign = Paint.Align.RIGHT
        canvas.drawText("${maxValue.roundToInt()} V", w, ty, tickPaint)
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val h = dp(46f).toInt() + paddingTop + paddingBottom
        setMeasuredDimension(
            getDefaultSize(suggestedMinimumWidth, widthMeasureSpec),
            resolveSize(h, heightMeasureSpec)
        )
    }
}

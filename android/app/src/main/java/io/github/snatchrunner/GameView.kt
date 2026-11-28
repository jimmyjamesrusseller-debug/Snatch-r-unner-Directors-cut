package io.github.snatchrunner

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.RectF
import android.view.MotionEvent
import android.view.View
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.min

/** Shows the game picture and on-screen pad controls (D-pad, A, B, C, Start). */
class GameView(context: Context) : View(context) {

    /** Buttons held right now, as [Pad] bits. Read by the emulation thread. */
    @Volatile
    var pad = 0
        private set

    private val lock = Any()
    private val frame = Bitmap.createBitmap(SCREEN_W, SCREEN_H, Bitmap.Config.ARGB_8888)
    private var frameWidth = SCREEN_W
    private val src = Rect()
    private val gameRect = RectF()
    private val picturePaint = Paint().apply { isFilterBitmap = false }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        textAlign = Paint.Align.CENTER
    }

    private class Control(val label: String, val bits: Int) {
        var cx = 0f
        var cy = 0f
        var r = 0f
    }

    private val dpad = Control("", 0)
    private val buttons = listOf(Control("A", Pad.A), Control("B", Pad.B), Control("C", Pad.C), Control("START", Pad.START))

    /** Called from the emulation thread with a finished frame. */
    fun present(pixels: IntArray, width: Int) {
        synchronized(lock) {
            frame.setPixels(pixels, 0, SCREEN_W, 0, 0, SCREEN_W, SCREEN_H)
            if (width > 0) frameWidth = width
        }
        postInvalidateOnAnimation()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        val fw = w.toFloat()
        val fh = h.toFloat()
        val (a, b, c, start) = buttons
        if (h >= w) {
            // Portrait: picture on top (4:3), controls underneath.
            val gh = fw * 3f / 4f
            gameRect.set(0f, 0f, fw, gh)
            val top = gh
            val area = fh - top
            val r = min(fw * 0.2f, area * 0.3f)
            dpad.cx = fw * 0.27f; dpad.cy = top + area * 0.45f; dpad.r = r
            val br = r * 0.42f
            a.cx = fw * 0.60f; a.cy = top + area * 0.55f
            b.cx = fw * 0.75f; b.cy = top + area * 0.45f
            c.cx = fw * 0.90f; c.cy = top + area * 0.35f
            listOf(a, b, c).forEach { it.r = br }
            start.cx = fw * 0.5f; start.cy = top + area * 0.85f; start.r = br * 0.8f
        } else {
            // Landscape: picture fills the height, controls on both sides over the edges.
            val gw = fh * 4f / 3f
            gameRect.set((fw - gw) / 2f, 0f, (fw + gw) / 2f, fh)
            val r = fh * 0.2f
            dpad.cx = r * 1.3f; dpad.cy = fh - r * 1.4f; dpad.r = r
            val br = r * 0.45f
            a.cx = fw - br * 5.2f; a.cy = fh - br * 1.6f
            b.cx = fw - br * 3.2f; b.cy = fh - br * 2.6f
            c.cx = fw - br * 1.2f; c.cy = fh - br * 3.6f
            listOf(a, b, c).forEach { it.r = br }
            start.cx = fw / 2f; start.cy = fh - br; start.r = br * 0.7f
        }
    }

    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(Color.BLACK)
        synchronized(lock) {
            src.set(0, 0, frameWidth, SCREEN_H)
            canvas.drawBitmap(frame, src, gameRect, picturePaint)
        }
        val held = pad
        fill.color = if (held and (Pad.UP or Pad.DOWN or Pad.LEFT or Pad.RIGHT) != 0) 0x66FFFFFF else 0x33FFFFFF
        canvas.drawCircle(dpad.cx, dpad.cy, dpad.r, fill)
        text.textSize = dpad.r * 0.35f
        canvas.drawText("▲", dpad.cx, dpad.cy - dpad.r * 0.55f, text)
        canvas.drawText("▼", dpad.cx, dpad.cy + dpad.r * 0.75f, text)
        canvas.drawText("◀", dpad.cx - dpad.r * 0.65f, dpad.cy + dpad.r * 0.1f, text)
        canvas.drawText("▶", dpad.cx + dpad.r * 0.65f, dpad.cy + dpad.r * 0.1f, text)
        for (b in buttons) {
            fill.color = if (held and b.bits != 0) 0x88FFFFFF.toInt() else 0x33FFFFFF
            canvas.drawCircle(b.cx, b.cy, b.r, fill)
            text.textSize = if (b.label.length > 1) b.r * 0.45f else b.r * 0.8f
            canvas.drawText(b.label, b.cx, b.cy + text.textSize * 0.35f, text)
        }
    }

    override fun onTouchEvent(e: MotionEvent): Boolean {
        var bits = 0
        val lifted = when (e.actionMasked) {
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> -2
            MotionEvent.ACTION_POINTER_UP -> e.actionIndex
            else -> -1
        }
        if (lifted != -2) {
            for (i in 0 until e.pointerCount) {
                if (i == lifted) continue
                bits = bits or hit(e.getX(i), e.getY(i))
            }
        }
        if (bits != pad) {
            pad = bits
            invalidate()
        }
        return true
    }

    private fun hit(x: Float, y: Float): Int {
        val dx = x - dpad.cx
        val dy = y - dpad.cy
        val d = hypot(dx, dy)
        if (d <= dpad.r * 1.25f && d >= dpad.r * 0.2f) {
            // 8 directions, 45 degrees each.
            val sector = Math.floorMod(Math.round(Math.toDegrees(atan2(dy.toDouble(), dx.toDouble())) / 45.0).toInt(), 8)
            return when (sector) {
                0 -> Pad.RIGHT
                1 -> Pad.RIGHT or Pad.DOWN
                2 -> Pad.DOWN
                3 -> Pad.DOWN or Pad.LEFT
                4 -> Pad.LEFT
                5 -> Pad.LEFT or Pad.UP
                6 -> Pad.UP
                else -> Pad.UP or Pad.RIGHT
            }
        }
        for (b in buttons) if (hypot(x - b.cx, y - b.cy) <= b.r * 1.2f) return b.bits
        return 0
    }

    companion object {
        const val SCREEN_W = 320
        const val SCREEN_H = 224
    }
}

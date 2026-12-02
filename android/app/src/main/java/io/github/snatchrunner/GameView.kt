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

/** Shows the game picture and on-screen pad controls (D-pad, A, B, C, Start). A tap on the
 *  picture picks the menu row there (the core moves the highlight and presses A). In shooting scenes, with the light gun
 *  on, a tap on the picture aims and shoots there instead; a tap off the picture, or a second
 *  finger, shoots off the screen, which reloads. */
class GameView(context: Context) : View(context) {

    /** Buttons held right now, as [Pad] bits. Read by the emulation thread. */
    @Volatile
    var pad = 0
        private set

    /** Light gun (Konami Justifier in port 2) on or off. */
    @Volatile
    var gunEnabled = true

    /** Set each frame: the game is in a shooting scene (it is using the gun). */
    @Volatile
    var gunInUse = false

    /** The light gun for one frame, in picture pixels. */
    class Gun(val connected: Boolean, val x: Int, val y: Int, val onScreen: Boolean, val trigger: Boolean)

    private val gunLock = Any()
    private var gunX = 0
    private var gunY = 0
    private var gunOnScreen = false
    private val shotPointers = HashSet<Int>()  // fingers that are shooting (not on a control)
    private var shots = 0                      // shots started; the emulation thread catches up
    private var seenShots = 0
    private var holdFrames = 0
    private var lastTrigger = false
    private var shotAtMs = 0L
    private var menuTap: IntArray? = null      // picture pixel of a tap outside shooting scenes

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
    // The light gun's own Start button (shown while the gun is on).
    private val gunStart = Control("GUN START", GUN_START)
    private fun controls() = if (gunEnabled) buttons + gunStart else buttons

    /** Called from the emulation thread with a finished frame. */
    fun present(pixels: IntArray, width: Int) {
        synchronized(lock) {
            frame.setPixels(pixels, 0, SCREEN_W, 0, 0, SCREEN_W, SCREEN_H)
            if (width > 0) frameWidth = width
        }
        postInvalidateOnAnimation()
    }

    /** Called once per frame by the emulation thread. A shot holds the trigger for at least
     *  [SHOT_FRAMES] frames, and a new shot lets go for one frame first, so every tap counts. */
    fun gunFrame(): Gun = synchronized(gunLock) {
        var trigger: Boolean
        if (shots != seenShots && lastTrigger) {
            trigger = false
        } else {
            if (shots != seenShots) {
                seenShots = shots
                holdFrames = SHOT_FRAMES
            } else if (holdFrames > 0) {
                holdFrames--
            }
            trigger = shotPointers.isNotEmpty() || holdFrames > 0
        }
        lastTrigger = trigger
        Gun(gunEnabled, gunX, gunY, gunOnScreen, trigger)
    }

    /** Called once per frame by the emulation thread: a new tap on the picture outside shooting
     *  scenes (picture pixel x, y), or null. */
    fun takeMenuTap(): IntArray? = synchronized(gunLock) { menuTap.also { menuTap = null } }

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
            gunStart.cx = fw * 0.8f; gunStart.cy = start.cy; gunStart.r = br * 0.8f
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
            gunStart.cx = fw / 2f + br * 2.4f; gunStart.cy = start.cy; gunStart.r = br * 0.7f
        }
    }

    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(Color.BLACK)
        synchronized(lock) {
            src.set(0, 0, frameWidth, SCREEN_H)
            canvas.drawBitmap(frame, src, gameRect, picturePaint)
        }
        val sinceShot = System.currentTimeMillis() - shotAtMs
        if (sinceShot < 200) {
            synchronized(gunLock) {
                if (gunOnScreen) {
                    val sx = gameRect.left + (gunX + 0.5f) * gameRect.width() / frameWidth
                    val sy = gameRect.top + (gunY + 0.5f) * gameRect.height() / SCREEN_H
                    fill.color = 0xCCFF4040.toInt()
                    canvas.drawCircle(sx, sy, gameRect.height() / 40f, fill)
                }
            }
            postInvalidateOnAnimation()
        }
        val held = pad
        fill.color = if (held and (Pad.UP or Pad.DOWN or Pad.LEFT or Pad.RIGHT) != 0) 0x66FFFFFF else 0x33FFFFFF
        canvas.drawCircle(dpad.cx, dpad.cy, dpad.r, fill)
        text.textSize = dpad.r * 0.35f
        canvas.drawText("▲", dpad.cx, dpad.cy - dpad.r * 0.55f, text)
        canvas.drawText("▼", dpad.cx, dpad.cy + dpad.r * 0.75f, text)
        canvas.drawText("◀", dpad.cx - dpad.r * 0.65f, dpad.cy + dpad.r * 0.1f, text)
        canvas.drawText("▶", dpad.cx + dpad.r * 0.65f, dpad.cy + dpad.r * 0.1f, text)
        for (b in controls()) {
            fill.color = if (held and b.bits != 0) 0x88FFFFFF.toInt() else 0x33FFFFFF
            canvas.drawCircle(b.cx, b.cy, b.r, fill)
            text.textSize = if (b.label.length > 5) b.r * 0.3f else if (b.label.length > 1) b.r * 0.45f else b.r * 0.8f
            canvas.drawText(b.label, b.cx, b.cy + text.textSize * 0.35f, text)
        }
    }

    override fun onTouchEvent(e: MotionEvent): Boolean {
        synchronized(gunLock) {
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                    val i = e.actionIndex
                    val x = e.getX(i)
                    val y = e.getY(i)
                    val shooting = gunEnabled && gunInUse
                    if (hit(x, y) == 0 && !shooting && gameRect.contains(x, y)) {
                        // Not a shooting scene: a tap on the picture picks the menu row there.
                        val w = synchronized(lock) { frameWidth }
                        menuTap = intArrayOf(((x - gameRect.left) * w / gameRect.width()).toInt().coerceIn(0, w - 1),
                                             ((y - gameRect.top) * SCREEN_H / gameRect.height()).toInt().coerceIn(0, SCREEN_H - 1))
                    } else if (shooting && hit(x, y) == 0) {
                        // On the picture: shoot there. Off it, or a second finger: reload.
                        aim(x, y, gameRect.contains(x, y) && shotPointers.isEmpty())
                        shotPointers.add(e.getPointerId(i))
                        ++shots
                        shotAtMs = System.currentTimeMillis()
                    }
                }
                MotionEvent.ACTION_MOVE -> {
                    // Holding the first shooting finger down and sliding it moves the aim.
                    if (shotPointers.size == 1 && gunOnScreen) {
                        val i = e.findPointerIndex(shotPointers.first())
                        if (i >= 0 && gameRect.contains(e.getX(i), e.getY(i))) aim(e.getX(i), e.getY(i), true)
                    }
                }
                MotionEvent.ACTION_POINTER_UP -> shotPointers.remove(e.getPointerId(e.actionIndex))
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> shotPointers.clear()
            }
        }
        var bits = 0
        val lifted = when (e.actionMasked) {
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> -2
            MotionEvent.ACTION_POINTER_UP -> e.actionIndex
            else -> -1
        }
        if (lifted != -2) {
            for (i in 0 until e.pointerCount) {
                if (i == lifted) continue
                if (synchronized(gunLock) { e.getPointerId(i) in shotPointers }) continue
                bits = bits or hit(e.getX(i), e.getY(i))
            }
        }
        if (bits != pad) {
            pad = bits
            invalidate()
        }
        return true
    }

    /** Points the gun at a screen position (call with gunLock held). */
    private fun aim(x: Float, y: Float, onScreen: Boolean) {
        gunOnScreen = onScreen
        if (!onScreen) return
        val w = synchronized(lock) { frameWidth }
        gunX = ((x - gameRect.left) * w / gameRect.width()).toInt().coerceIn(0, w - 1)
        gunY = ((y - gameRect.top) * SCREEN_H / gameRect.height()).toInt().coerceIn(0, SCREEN_H - 1)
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
        for (b in controls()) if (hypot(x - b.cx, y - b.cy) <= b.r * 1.2f) return b.bits
        return 0
    }

    companion object {
        const val SCREEN_W = 320
        const val SCREEN_H = 224
        private const val SHOT_FRAMES = 4
        /** In [pad]: the light gun's Start button (not a pad button). */
        const val GUN_START = 0x100
    }
}

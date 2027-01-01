package org.recompia.pkp

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.Shader
import android.os.Handler
import android.os.HandlerThread
import android.view.Surface

/** The game in a VR headset: the same activity under the headset's immersive category; the runtime opens the session ([vr] active). */
class VrActivity : GameActivity() {
    private var guide: VrGuide? = null
    private var surface: Surface? = null
    @Volatile private var asked = -1L
    @Volatile private var askedMap = 0L
    @Volatile private var askedHeld = 0L
    @Volatile private var askedTouch = 0L
    private var painted = LongArray(3) { -1L }   // on the drawer's thread: state, map, held of the picture
    @Volatile private var drawn = -1L
    private val drawer by lazy { Handler(HandlerThread("vr guide").apply { start() }.looper) }

    /** Called once by the runtime (os_android_xr.cpp open_art) on its own thread, before the first picture: 0 when nothing could be drawn. */
    private fun drawArt(surface: Surface): Int {
        guide = VrGuide(this)
        this.surface = surface
        return if (paint(0L, 0L, 0L, 0L)) 1 else 0
    }

    /** The runtime asks for the picture of `state` with the buttons of `map` and `held` and the controllers as `touch` says (VrGuide) whenever a part of it is to be seen; returns the state it shows now. */
    private fun guide(state: Long, map: Long, held: Long, touch: Long): Long {
        if (state != asked || map != askedMap || held != askedHeld || touch != askedTouch) {
            asked = state
            askedMap = map
            askedHeld = held
            askedTouch = touch
            drawer.post { if (state == asked && map == askedMap && held == askedHeld && touch == askedTouch) { if (paint(state, map, held, touch)) drawn = state else asked = -1L } }
        }
        return drawn
    }

    /** The tile at a place of the sheet, 0: none. On the runtime's thread, so with a drawing of its own. */
    private val tiles by lazy { VrGuide(this) }
    private fun tile(state: Long, x: Float, y: Float): Int = tiles.tile(state, x, y)

    /** Destroyed without being ended: SDL cannot start twice in a process, coming back would end it at once, like a crash. So the process goes too, and Play starts a new one. */
    override fun onDestroy() {
        super.onDestroy()
        if (isFinishing) return
        android.util.Log.w("Recompia", "the system destroyed the game without ending it: configuration $isChangingConfigurations %x".format(changingConfigurations))
        android.os.Process.killProcess(android.os.Process.myPid())
    }

    private fun paint(state: Long, map: Long, held: Long, touch: Long): Boolean {
        val out = surface ?: return false
        return runCatching {   // the session can end while a card is drawn
            // only a button or a stick: only the two controllers are drawn, the rest stays (the surface may ask for all of it)
            val few = Rect(VrGuide.PADS)
            val same = map == painted[1] && held == painted[2] && (state xor painted[0]) and BUTTONS.inv() == 0L && state shr 15 and 3L == 0L
            val canvas = out.lockCanvas(if (same) few else null)
            try {
                canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
                if (same && few == VrGuide.PADS) guide?.pads(canvas, state, map, held, touch)
                else {
                    guide?.draw(canvas, state, map, held, touch)
                    canvas.translate(0f, 300f + VrGuide.BELOW_SHEET)
                    drawPointer(canvas)
                }
                painted = longArrayOf(state, map, held)
            } finally {
                out.unlockCanvasAndPost(canvas)
            }
        }.isSuccess
    }

    private fun drawPointer(c: Canvas) {
        val p = Paint(Paint.ANTI_ALIAS_FLAG)
        p.color = 0x99000000.toInt()
        c.drawCircle(40f, 1036f, 30f, p)
        p.color = Color.WHITE
        c.drawCircle(40f, 1036f, 24f, p)
        p.color = 0xFF2F9BFF.toInt()
        c.drawCircle(40f, 1036f, 16f, p)
        // the beam: its lower end is at the hand; white with blue edges, so it shows on the light menus too
        fun beam(half: Float, color: Int) {
            val faint = ((color ushr 24) * 3 / 5 shl 24) or (color and 0x00FFFFFF)   // clearly there from the hand on
            p.shader = LinearGradient(0f, 1064f, 0f, 1048f, faint, color, Shader.TileMode.CLAMP)
            c.drawRect(96f - half, 1004f, 96f + half, 1072f, p)
        }
        beam(8f, 0xE62F7FD6.toInt())
        beam(4f, 0xFFFFFFFF.toInt())
        // building: a ring in place of the dot where nothing can be done
        p.shader = null
        p.style = Paint.Style.STROKE
        p.color = 0x99000000.toInt()
        p.strokeWidth = 16f
        c.drawCircle(200f, 1036f, 20f, p)
        p.color = 0xFFC7CCD6.toInt()
        p.strokeWidth = 8f
        c.drawCircle(200f, 1036f, 20f, p)
        // the words at a hand whose press found the bag full or did not get the thing, each in the middle of 640 x 72 from 1380 down
        p.style = Paint.Style.FILL
        p.typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        p.textAlign = Paint.Align.CENTER
        for ((n, id) in listOf(R.string.vr_bag_full, R.string.vr_stuck).withIndex()) {
            val text = getString(id)
            val x = 320f + 640f * n
            p.textSize = 44f
            p.textSize *= minOf(1f, 570f / p.measureText(text))
            val half = p.measureText(text) / 2 + 32f
            p.color = 0xF0161B26.toInt()
            c.drawRoundRect(RectF(x - half, 1081f, x + half, 1151f), 35f, 35f, p)
            p.color = 0xFFFF8A80.toInt()
            c.drawText(text, x, 1116f - (p.ascent() + p.descent()) / 2, p)
        }
    }

    private companion object {
        const val BUTTONS = 0x1FFFL shl 23   // VrGuide state: the buttons held
    }
}

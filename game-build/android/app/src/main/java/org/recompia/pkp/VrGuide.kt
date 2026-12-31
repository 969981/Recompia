package org.recompia.pkp

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import java.util.Locale
import kotlin.math.atan2
import kotlin.math.hypot

/**
 * What the headset explains (xr_guide.cpp guide_layers places the parts, xr_tips.h decides when):
 * - the sheet, 1600 x 900: both controllers with what each button does now and tiles to point at, or the settings, or the loading card; its
 *   left and right 800 x 460 are also shown alone at a controller the player looks at,
 * - one line to do, 1000 x 200 from y 900; the view's name, 800 x 64 from y 1110; the two controllers alone, 300 x 400 from x 1000, y 900.
 * Everything it says is in WORDS, FIXED, GESTURES, LINES, TILES and OPTIONS. WORDS says what each button of the game is for, never where it is: that
 * comes with `map`, so the sheet, the labels at the hands, the lines to do and the lit controllers follow a new table of buttons by themselves.
 * `state` is the runtime's (xr_guide.cpp guide_layers): bits 0..2 what the player does, 4..6 the view, 3 and 7 the first and the second half of a line are done, 8..12 the line plus 1, 13 blocks are
 * pointed at with a lifted finger, 14 left-handed, 15..16 the page, 17..22 the tile pointed at, 23..35 the buttons held (Pad::Act),
 * 36..51 the settings' choices, two bits each, on that page only; else 50 the line is done,
 * 63 the bag is open, where the menu button goes back,
 * 51..57 how far the view is in 10 cm and 58..62 its size in tenths while both grips hold it, 0: the view's name.
 * `map` is the game's button behind each input now, 5 bits each (xr_buttons.h, the table of [vr] buttons), for this view and what the player does; `longer` the same for a long press, where that is another one.
 * `touch` is how the sticks, triggers and grips are now: 4 bits each for left x, y, right x, y (1..15, 8 the middle, y up), from bit 16 three each for the
 * triggers and then the grips (0..7).
 */
class VrGuide(private val context: Context) {
    private enum class Part(val color: Int) {
        TRIGGER(0xFFFFB35C.toInt()), UPPER(0xFFFF8F9E.toInt()), LOWER(0xFF7CC4FF.toInt()), GRIP(0xFF7FD6A0.toInt()),
        STICK(0xFFD5B3FF.toInt()), PRESS(0xFFD5B3FF.toInt()), MENU(0xFFF4E27A.toInt()), LIFT(0xFFFFB35C.toInt())
    }

    /** The hand that walks, the one that acts ([vr] left_handed swaps them), or the left controller whatever the hand. */
    private enum class Hand { WALKS, ACTS, LEFT }

    /** The words of one thing in the world, with a thing in the hand, in a menu, in a talk, with food in the hand; 0: no use then. */
    private class Use(vararg val words: Int)

    /** An input with a use now, `verb`, and its word where that says more in this view. */
    private class Key(val right: Boolean, val part: Part, val verb: Int, val word: Int = verb, val long: Boolean = false)

    /** What to do (`verb`, one of WORDS or FIXED or a GESTURE's, which tells its button) and what the line says; `then`: a second thing beside it. */
    private class Line(val verb: Int, val text: Int = verb, val then: Line? = null)

    /** Something both hands do together. */
    private class Gesture(val part: Part, val text: Int, vararg val views: Int)

    /** `open`: also over a menu or a talk. */
    private class Tile(val id: Int, val text: Int, val open: Boolean = true, val experimental: Boolean = false)

    private class Option(val title: Int, val choices: List<Any>)

    private class Spot(val id: Int, val x0: Float, val y0: Float, val x1: Float, val y1: Float, val words: String, val chosen: Boolean, val works: Boolean, val experimental: Boolean = false)

    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL) }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val glow = Paint(Paint.ANTI_ALIAS_FLAG)   // always with a shader
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND }
    private var state = 0L
    private var touch = 0L
    private var keys = emptyList<Key>()

    private fun bits(at: Int, n: Int) = (state shr at).toInt() and ((1 shl n) - 1)
    private val doing get() = bits(0, 3)
    private val view get() = bits(4, 3)
    private val lift get() = bits(13, 1) == 1
    private val leftHanded get() = bits(14, 1) == 1
    private val page get() = bits(15, 2)
    private val asleep get() = when (bits(8, 5) - MISSING) { 0 -> R.string.vr_no_pad; 1 -> R.string.vr_no_pad_left; 2 -> R.string.vr_no_pad_right; 3 -> R.string.vr_paused; else -> 0 }

    private fun s(id: Int) = context.getString(id)

    private fun push(right: Boolean, y: Int) = (((touch shr (if (right) 8 else 0) + 4 * y).toInt() and 15).takeIf { it > 0 } ?: 8).minus(8) / 7f
    private fun pull(right: Boolean, grip: Boolean) = ((touch shr 16 + (if (grip) 6 else 0) + (if (right) 3 else 0)).toInt() and 7) / 7f

    fun draw(c: Canvas, state: Long, map: Long, longer: Long, touch: Long) {
        read(state, map, longer, touch)
        cards(c)
    }

    private fun read(state: Long, map: Long, longer: Long, touch: Long) {
        this.state = state
        this.touch = touch
        val now = when (doing) { HOLD -> 1; MENU -> 2; TALK -> 3; FOOD -> 4; else -> 0 }
        val fixed = FIXED.filter { (hand, part) -> part != Part.LIFT || (lift && hand == Hand.ACTS) }.map { (hand, part, use) -> Key(right(hand), part, use.words[now], use.words[now].let { if (it == R.string.vr_pad_look) LOOKS[view] ?: it else if (it == R.string.vr_do_next) R.string.vr_line_next else if (it == R.string.vr_pad_menu && state < 0) R.string.vr_do_back else it }) }
        fun mapped(map: Long, long: Boolean) = INPUTS.mapIndexed { i, (hand, part) ->
            val game = (map shr 5 * i).toInt() and 31
            val pointer = part == Part.TRIGGER && (now == 2 || now == 3)   // it chooses then
            Key(right(hand), part, verb = if (!pointer && doing == WATER && game == 1 /* b */) R.string.vr_do_surf else if (!pointer) WORDS[game]?.words?.get(now) ?: 0 else if (long) 0 else R.string.vr_do_choose, long = long)
        }
        keys = (fixed + mapped(map, false) + mapped(longer, true).map { if (it.verb == R.string.vr_pad_focus) Key(it.right, it.part, R.string.vr_do_focus, long = true) else it }).filter { it.verb != 0 }   // tapped that button takes out, held it is for looking at one thing
    }

    private fun shown() = LINES.getOrNull(bits(8, 5) - 1)

    /** The two controllers alone, PADS of the picture. */
    fun pads(c: Canvas, state: Long, map: Long, longer: Long, touch: Long) {
        read(state, map, longer, touch)
        c.translate(0f, BELOW_SHEET)
        pads(c)
    }

    private fun pads(c: Canvas) {
        val shown = shown()
        for (right in listOf(false, true)) {
            c.save()
            c.translate(if (right) 1450f else 1150f, 800f)
            c.scale(.85f, .85f)
            controller(c, right, if (shown == null) null else parts(shown.verb, right) + (shown.then?.let { parts(it.verb, right) } ?: emptySet()), Part.entries.filter { held(right, it) }.toSet())
            c.restore()
        }
    }

    private fun cards(c: Canvas) {
        when (page) {
            BUTTONS -> sheet(c)
            SETTINGS -> settings(c)
            LOADING -> loading(c)
        }
        c.save()
        c.translate(0f, BELOW_SHEET)
        alone(c)
        c.restore()
    }

    /** What is shown without the sheet: the line to do, the two controllers, the view's name. */
    private fun alone(c: Canvas) {
        val shown = shown()
        if (asleep != 0) {
            box(c, 4f, 904f, 996f, 1096f, 60f, CARD)
            block(c, s(asleep), 500f, 1000f, 900f, 58f)
        } else if (shown?.then != null) two(c, shown, shown.then) else if (shown != null) todo(c, shown, bits(50, 1) == 1)
        pads(c)
        box(c, 2f, 1112f, 798f, 1172f, 30f, CARD)
        if (bits(51, 12) != 0) {   // no words: both hands, how far, how big
            c.save()
            c.translate(110f, 1142f)
            c.scale(.72f, .72f)
            both(c, Part.GRIP, 0f, 0f)
            c.restore()
            words(c, String.format(Locale.getDefault(), "%.1f m", bits(51, 7) / 10f), 330f, 1159f, 46f, Color.WHITE, Paint.Align.CENTER, 240f)
            words(c, "${bits(58, 5) * 10} %", 600f, 1159f, 46f, Color.WHITE, Paint.Align.CENTER, 240f)
        } else words(c, s(VIEWS.firstOrNull { it.id == view + 1 }?.text ?: R.string.vr_view_table), 400f, 1159f, 46f, Color.WHITE, Paint.Align.CENTER, 740f)
    }

    /** The tile at a place of the sheet, 0: none. */
    fun tile(state: Long, x: Float, y: Float): Int {
        this.state = state
        return spots().firstOrNull { it.works && x in it.x0..it.x1 && y in it.y0..it.y1 }?.id ?: 0
    }

    private fun right(hand: Hand) = if (hand == Hand.LEFT) false else (hand == Hand.ACTS) != leftHanded

    private fun key(verb: Int) = keys.filter { it.verb == verb }.minByOrNull { if (it.part == Part.TRIGGER) 0 else 1 }   // where two do it, the finger that is there
    private fun gesture(verb: Int) = if (verb == RETURN.text) RETURN else GESTURES.firstOrNull { it.text == verb }
    private fun parts(verb: Int, right: Boolean): Set<Part> =
        setOfNotNull(gesture(verb)?.part ?: key(verb)?.takeIf { it.right == right }?.part)

    /** What a button does, at its place beside the controller: the tap, or the long press where a tap does nothing. */
    // What both grips do together stands at the one that does nothing by itself.
    private fun pair(right: Boolean) = GESTURES.firstOrNull { it.part == Part.GRIP && view in it.views && right == leftHanded && doing != MENU && doing != TALK && keys.none { k -> k.right == right && k.part == Part.GRIP } }
    private fun beside(k: Key) = !k.long || keys.none { !it.long && it.right == k.right && it.part == k.part }
    private fun says(k: Key) = if (k.long) s(R.string.vr_hold).format(s(k.word)) else s(k.word)

    private fun held(right: Boolean, part: Part) = bits(23 + when (part) {   // Pad::Act
        Part.STICK -> if (right) 1 else 0
        Part.PRESS -> if (right) 11 else 10
        Part.TRIGGER, Part.LIFT -> if (right) 3 else 2
        Part.GRIP -> if (right) 5 else 4
        Part.LOWER -> if (right) 6 else 8
        Part.UPPER -> if (right) 7 else 9
        Part.MENU -> 12
    }, 1) == 1

    // The sheet

    private fun spots(): List<Spot> = buildList {
        fun row(tiles: List<Tile>, y0: Float, y1: Float) = tiles.forEachIndexed { i, t ->
            val wide = (1600f - 48f + 16f) / tiles.size
            val x0 = 24f + i * wide
            add(Spot(t.id, x0, y0, x0 + wide - 16f, y1, s(t.text), t.id == view + 1, t.open || (doing != MENU && doing != TALK), experimental = t.experimental))
        }
        if (page == BUTTONS) {
            row(VIEWS, 622f, 742f)
            row(TILES, 758f, 878f)
        } else if (page == SETTINGS) {
            OPTIONS.forEachIndexed { i, o ->
                o.choices.forEachIndexed { k, words ->
                    val x0 = 500f + k * 362f
                    val y0 = 14f + i * ROW
                    add(Spot(OPTION + i * 3 + k, x0, y0, x0 + 346f, y0 + ROW - 10f, if (words is Int) s(words) else words as String, bits(36 + 2 * i, 2) == k, true))
                }
            }
            row(BELOW, 754f, 880f)
        }
    }

    /** An experimental view's tile: its name on one line, "Experimental" below. */
    private fun marked(c: Canvas, t: Spot, x: Float, y: Float, room: Float, color: Int, mark: Int) {
        words(c, t.words, x, y - 4f, 44f, color, Paint.Align.CENTER, room)
        words(c, s(R.string.vr_experimental), x, y + 37f, 34f, mark, Paint.Align.CENTER, room)
    }

    private fun tiles(c: Canvas) {
        for (t in spots()) {
            val on = t.id == bits(17, 6)
            box(c, t.x0, t.y0, t.x1, t.y1, 30f, if (on) Color.WHITE else if (t.chosen) CHOSEN else CHIP)
            if (on) box(c, t.x0 + 6f, t.y0 + 6f, t.x1 - 6f, t.y1 - 6f, 25f, if (t.chosen) CHOSEN else 0xFF3B4866.toInt())
            val pic = if (t.id == TABLE + 1) 100f else 0f
            if (pic > 0f) model(c, t.x0 + 64f, (t.y0 + t.y1) / 2)
            val color = if (t.works) Color.WHITE else GREY
            if (t.experimental) marked(c, t, (t.x0 + pic + t.x1) / 2, (t.y0 + t.y1) / 2, t.x1 - t.x0 - pic - 20f, color, if (t.chosen || !t.works) color else 0xFFFFC47E.toInt())
            else block(c, t.words, (t.x0 + pic + t.x1) / 2, (t.y0 + t.y1) / 2, t.x1 - t.x0 - pic - 20f, SIZE, Paint.Align.CENTER, color)
        }
    }

    /** The Table's small picture: a slice of a green world with a hill and a tree, 90 x 80. */
    private fun model(c: Canvas, x: Float, y: Float) {
        fun shape(color: Long, vararg p: Float) {
            fill.color = color.toInt()
            c.drawPath(android.graphics.Path().apply { moveTo(x + p[0], y + p[1]); for (i in 2 until p.size step 2) lineTo(x + p[i], y + p[i + 1]); close() }, fill)
        }
        shape(0xFF8A6242, -45f, 6f, 0f, 27f, 0f, 42f, -45f, 21f)
        shape(0xFF6E4C33, 45f, 6f, 0f, 27f, 0f, 42f, 45f, 21f)
        shape(0xFF6CC05A, -45f, 6f, 0f, -15f, 45f, 6f, 0f, 27f)
        shape(0xFF8FD873, -32f, 4f, -14f, -22f, 6f, 2f, -12f, 12f)
        shape(0xFF6E4C33, 15f, -8f, 20f, -8f, 20f, 10f, 15f, 10f)
        fill.color = 0xFF2F9E5B.toInt()
        c.drawCircle(x + 17.5f, y - 17f, 14f, fill)
    }

    /** Two cards: what each button does, and what can be chosen here. */
    private fun sheet(c: Canvas) {
        box(c, 0f, 0f, 1600f, 576f, 36f, CARD)
        box(c, 0f, 600f, 1600f, 1008f, 36f, CARD)
        val row = 512f
        for (right in listOf(false, true)) hand(c, right)
        // what both hands do together, and what has no place beside a controller
        if (doing != MENU && doing != TALK) {
            val signs = GESTURES.filter { view in it.views && it != pair(leftHanded) }.map<Gesture, Pair<String, (Float) -> Unit>> { g -> s(g.text) to { x -> both(c, g.part, x, row) } } +
                keys.filter { !beside(it) || it.part == Part.PRESS || (it.part == Part.LIFT && !it.right) }.map { k -> says(k) to { x -> sign(c, k.part, x, row, k.right) } }
            signs.forEachIndexed { i, (what, sign) ->
                val wide = 1560f / maxOf(signs.size, 2)
                sign(100f + wide * i)
                block(c, what, 176f + wide * i, row, wide - 170f, SIZE, Paint.Align.LEFT)
            }
        }
        tiles(c)
        close(c)
    }

    private fun close(c: Canvas) {
        val what = s(R.string.ui_close)
        val y = 944f
        text.textSize = SIZE
        val x = 800f - (text.measureText(what) + 150f) / 2
        sign(c, Part.UPPER, x + 32f, y, !leftHanded)
        sign(c, Part.MENU, x + 100f, y, false)
        words(c, what, x + 150f, y + 18f, SIZE, Color.WHITE, Paint.Align.LEFT, 700f)
    }

    /** One controller with a word at each button: 800 x 460. */
    private fun hand(c: Canvas, right: Boolean) {
        c.save()
        c.translate(if (right) 800f else 0f, 0f)
        val m = if (right) -1f else 1f
        val pair = pair(right)
        val with = keys.filter { it.right == right && beside(it) && it.part != Part.PRESS && (it.part != Part.LIFT || right) } + listOfNotNull(pair?.let { Key(right, Part.GRIP, it.text, it.text) })
        c.save()
        c.translate(400f, -76f)
        c.scale(.9f, .9f)
        controller(c, right, (keys.filter { it.right == right }.map { it.part } + listOfNotNull(pair?.part)).toSet(), Part.entries.filter { held(right, it) }.toSet())
        c.restore()
        for (k in with) {
            // each word beside its button: trigger, stick and menu on the outer side, the letters and the grip on the inner one, so no line crosses another
            val (x, y, row) = when (k.part) {
                Part.TRIGGER -> Triple(-38f, 76f, 0)
                Part.STICK -> Triple(-70f, 152f, 1)
                Part.MENU -> Triple(-22f, 226f, 2)
                Part.UPPER -> Triple(72f, 126f, 0)
                Part.LOWER -> Triple(62f, 188f, 1)
                Part.GRIP -> Triple(60f, 310f, 2)
                else -> Triple(0f, 0f, 2)
            }
            val side = (if (k.part == Part.TRIGGER || k.part == Part.STICK || k.part == Part.MENU || k.part == Part.LIFT) -1f else 1f) * m
            val mid = 82f + row * 146f
            val edge = 400f + side * 112f
            val lit = held(right, k.part) && k.part != Part.LIFT
            if (k.part != Part.LIFT) {
                fill.color = k.part.color
                fill.strokeWidth = 6f
                c.drawLine(edge, mid, 400f + x * m, y, fill)
            }
            val x0 = if (side < 0) edge - 280f else edge
            box(c, x0, mid - 68f, x0 + 280f, mid + 68f, 26f, k.part.color)
            if (!lit) box(c, x0 + 5f, mid - 63f, x0 + 275f, mid + 63f, 22f, CHIP)
            val color = if (lit) INK else Color.WHITE
            if (pair != null && k.part == Part.GRIP) {   // up to three lines, smaller
                text.textSize = 38f
                val short = text.measureText(s(k.word)) <= 240f   // two lines in all: both nearer to the middle
                words(c, s(R.string.vr_both), x0 + 140f, mid - (if (short) 11f else 29f), 38f, color, Paint.Align.CENTER, 262f)
                block(c, s(k.word), x0 + 140f, mid + (if (short) 24f else 19f), 240f, 38f, Paint.Align.CENTER, color)
            } else block(c, says(k), x0 + 140f, mid, 270f, SIZE, Paint.Align.CENTER, color)
        }
        c.restore()
    }

    private fun settings(c: Canvas) {
        box(c, 0f, 0f, 1600f, 900f, 36f, CARD)
        OPTIONS.forEachIndexed { i, o -> block(c, s(o.title), 32f, 9f + (i + .5f) * ROW, 440f, SIZE, Paint.Align.LEFT) }
        tiles(c)
    }

    /** While the game loads: its name, how long it takes over the empty bar, the player's own controllers to try, and a tip. The full bar is drawn
     *  under the cards: xr_guide.cpp guide_layers shows as much of it as is done. */
    private fun loading(c: Canvas) {
        val soft = 0xFFD6DBE6.toInt()
        val what = bits(17, 6)
        box(c, 0f, 0f, 1600f, 1008f, 36f, CARD)
        words(c, s(R.string.ui_app_name), 800f, 108f, 88f, Color.WHITE, Paint.Align.CENTER, 1400f)
        words(c, s(if (what >= 8) R.string.vr_load_world else R.string.vr_load), 800f, 194f, 52f, soft, Paint.Align.CENTER, 1500f)
        box(c, 320f, 236f, 1280f, 254f, 9f, 0xFF39435C.toInt())
        fill.shader = LinearGradient(0f, 0f, 960f, 0f, 0xFF5FD3A2.toInt(), 0xFF9C8CFF.toInt(), Shader.TileMode.CLAMP)
        c.drawRoundRect(RectF(0f, 1290f, 960f, 1308f), 9f, 9f, fill)
        fill.shader = null
        c.save()
        c.translate(0f, 300f)
        for (right in listOf(false, true)) hand(c, right)
        c.restore()
        words(c, s(if (asleep != 0) asleep else R.string.vr_load_try), 800f, 820f, SIZE, if (asleep != 0) Part.MENU.color else soft, Paint.Align.CENTER, 1500f)
        fill.color = 0xFF39435C.toInt()
        c.drawRect(560f, 862f, 1040f, 864f, fill)
        words(c, s(TIPS[what % 8 % TIPS.size]), 800f, 938f, SIZE, 0xFF9FE3C4.toInt(), Paint.Align.CENTER, 1500f)
    }

    // One line to do

    /** The button at the side of its hand, what it does beside it, and a tick once it was done. */
    private fun todo(c: Canvas, l: Line, done: Boolean) {
        val both = gesture(l.verb)
        val key = key(l.verb)
        if (both == null && key == null) return   // no button does it now
        box(c, 4f, 904f, 996f, 1096f, 60f, CARD)
        val right = both == null && key!!.right
        val x = if (right) 890f else 110f
        if (done) {
            tick(c, x, 62f)
        } else if (both != null) {
            c.save()
            c.translate(x, 1000f)
            c.scale(1.5f, 1.5f)
            both(c, both.part, 0f, 0f)
            c.restore()
        } else sign(c, key!!.part, x, 1000f, right, 2f)
        block(c, s(l.text), if (right) 405f else 595f, 1000f, 720f, 58f)
    }

    /** Two things in one line, each with its button and its own tick. */
    private fun two(c: Canvas, first: Line, second: Line) {
        box(c, 4f, 904f, 996f, 1096f, 60f, CARD)
        for ((l, x, room) in listOf(Triple(first, 104f, 226f), Triple(second, 490f, 416f))) {
            val k = key(l.verb) ?: continue
            if (bits(50, 1) == 1 || bits(if (l == first) 3 else 7, 1) == 1) tick(c, x, 56f) else sign(c, k.part, x, 1000f, k.right, 1.8f)
            val closes = l.text == R.string.vr_close_right
            block(c, s(if (closes && k.part != Part.GRIP) k.word else if (closes && !k.right) R.string.vr_close_left else l.text), x + 74f, 1000f, room, 56f, Paint.Align.LEFT)
        }
    }

    // Drawings

    private fun tick(c: Canvas, x: Float, r: Float) {
        fill.color = 0xFF4CC38A.toInt()
        c.drawCircle(x, 1000f, r, fill)
        fill.color = Color.WHITE
        fill.strokeWidth = 16f
        c.drawLine(x - 30f, 1002f, x - 8f, 1026f, fill)
        c.drawLine(x - 11f, 1028f, x + 32f, 977f, fill)
    }

    /** A button's own sign: a letter, the stick with its rim, the trigger, the grip. */
    private fun sign(c: Canvas, p: Part, x: Float, y: Float, right: Boolean, size: Float = 1f) {
        c.save()
        c.translate(x, y)
        c.scale(size, size)
        symbol(c, p, right)
        c.restore()
    }

    private fun name(p: Part, right: Boolean) = when (p) {
        Part.UPPER -> if (right) "B" else "Y"
        Part.LOWER -> if (right) "A" else "X"
        Part.MENU -> "≡"
        else -> ""
    }

    /** The same button of both hands. */
    private fun both(c: Canvas, p: Part, x: Float, y: Float) {
        for (right in listOf(false, true)) sign(c, p, x + if (right) 36f else -36f, y, right, .8f)
    }

    private fun box(c: Canvas, x0: Float, y0: Float, x1: Float, y1: Float, r: Float, color: Int) {
        fill.color = color
        c.drawRoundRect(RectF(x0, y0, x1, y1), r, r, fill)
    }

    // What is pressed turns white with a ring of its colour; a trigger and a grip fill with how far they are.

    private fun shade(color: Int, k: Float, white: Float = 0f): Int {
        fun ch(at: Int) = (((color shr at and 255) * k).coerceAtMost(255f) * (1 - white) + 255 * white).toInt() shl at
        return 0xFF000000.toInt() or ch(16) or ch(8) or ch(0)
    }

    /** `shape` with a dark rim, lit from above; `part` 0..1 of the way from `y0` to `y1` is white, and a ring of `color` is around it. */
    private fun solid(c: Canvas, shape: Path, y0: Float, y1: Float, color: Int, part: Float = 0f) {
        line.color = color
        line.strokeWidth = 10f + 12f * part
        if (part > 0) c.drawPath(shape, line)
        line.color = INK
        line.strokeWidth = 9f
        c.drawPath(shape, line)
        glow.shader = LinearGradient(0f, y0, 0f, y1, shade(color, 1f, .22f), shade(color, .82f), Shader.TileMode.CLAMP)
        c.drawPath(shape, glow)
        if (part <= 0) return
        c.save()
        c.clipPath(shape)
        fill.color = Color.WHITE
        c.drawRect(-140f, y0, 140f, y0 + (y1 - y0) * part, fill)
        c.restore()
    }

    private fun disc(c: Canvas, x: Float, y: Float, r: Float, top: Int, low: Int = top) {
        glow.shader = LinearGradient(0f, y - r, 0f, y + r, top, low, Shader.TileMode.CLAMP)
        c.drawCircle(x, y, r, glow)
    }

    private fun rounded(x0: Float, y0: Float, x1: Float, y1: Float, r: Float) = Path().apply { addRoundRect(RectF(minOf(x0, x1), y0, maxOf(x0, x1), y1), r, r, Path.Direction.CW) }

    /** The index trigger from above: wide, in front of everything. */
    private fun trigger(down: Float) = Path().apply {
        moveTo(-60f, 226f)
        cubicTo(-66f, 190f + down, -60f, 150f + down, -44f, 136f + down)
        cubicTo(-24f, 122f + down, 24f, 122f + down, 44f, 136f + down)
        cubicTo(60f, 150f + down, 66f, 190f + down, 60f, 226f)
        close()
    }

    /** One controller from above, its middle at x 0, from y 135 to 555. `use`: the buttons with a use now, the others are grey; null: all. `held`: pressed now. */
    private fun controller(c: Canvas, right: Boolean, use: Set<Part>?, held: Set<Part> = emptySet()) {
        val m = if (right) -1f else 1f
        fun color(p: Part) = if (use == null || p in use || (p == Part.STICK && Part.PRESS in use) || (p == Part.TRIGGER && Part.LIFT in use)) p.color else GREY
        val pull = pull(right, false)
        val grip = pull(right, true)
        solid(c, trigger(14f * pull), 128f + 14f * pull, 182f, color(Part.TRIGGER), pull)
        solid(c, rounded(20f * m, 372f, (82f - 10f * grip) * m, 484f, 18f), 372f, 484f, color(Part.GRIP), grip)
        val body = Path().apply {
            moveTo(-50f, 330f)
            cubicTo(-50f, 400f, -42f, 460f, -40f, 508f)
            cubicTo(-38f, 566f, 38f, 566f, 40f, 508f)
            cubicTo(42f, 460f, 50f, 400f, 50f, 330f)
            close()
        }
        line.color = INK
        line.strokeWidth = 9f
        c.drawPath(body, line)
        c.drawOval(RectF(-108f, 166f, 108f, 378f), line)
        glow.shader = LinearGradient(-50f, 0f, 50f, 0f, intArrayOf(0xFFB4BCCB.toInt(), 0xFFF3F6FB.toInt(), 0xFF98A1B3.toInt()), floatArrayOf(0f, .35f, 1f), Shader.TileMode.CLAMP)
        c.drawPath(body, glow)
        glow.shader = LinearGradient(0f, 166f, 0f, 378f, intArrayOf(Color.WHITE, 0xFFD9DFEA.toInt(), 0xFFA3ACBE.toInt()), floatArrayOf(0f, .55f, 1f), Shader.TileMode.CLAMP)
        c.drawOval(RectF(-108f, 166f, 108f, 378f), glow)
        glow.shader = LinearGradient(0f, 179f, 0f, 361f, 0xFF1B2130.toInt(), 0xFF343D52.toInt(), Shader.TileMode.CLAMP)
        c.drawOval(RectF(-94f, 179f, 94f, 361f), glow)
        stick(c, -38f * m, 254f, color(Part.STICK), push(right, 0), push(right, 1), Part.PRESS in held)
        cap(c, 50f * m, 224f, 29f, color(Part.UPPER), name(Part.UPPER, right), Part.UPPER in held)
        cap(c, 40f * m, 296f, 29f, color(Part.LOWER), name(Part.LOWER, right), Part.LOWER in held)
        if (!right) cap(c, -16f, 332f, 17f, color(Part.MENU), name(Part.MENU, false), Part.MENU in held)
    }

    /** `dx`, `dy`: where it is pushed, y up. */
    private fun stick(c: Canvas, x: Float, y: Float, color: Int, dx: Float, dy: Float, pressed: Boolean) {
        val far = hypot(dx, dy)
        disc(c, x, y, 46f, INK)
        disc(c, x, y, 42f, 0xFF3E4860.toInt())
        val kx = x + 13f * dx
        val ky = y - 13f * dy
        val r = if (pressed) 26f else 31f
        val on = if (pressed || far > .3f) Color.WHITE else color
        disc(c, kx, ky + 4f, r, INK)
        disc(c, kx, ky, r, shade(on, 1f, .2f), shade(on, .82f))
        disc(c, kx, ky, r * .6f, shade(on, .72f), shade(on, .95f))
        line.color = color
        line.strokeWidth = 6f
        if (pressed) c.drawCircle(kx, ky, r + 8f, line)
        if (far <= .3f) return
        c.save()   // an arrow the way it is pushed, inside the dark round
        c.translate(x, y)
        c.rotate(Math.toDegrees(atan2(-dy, dx).toDouble()).toFloat())
        val arrow = Path().apply { moveTo(41f, 0f); lineTo(24f, -14f); lineTo(24f, 14f); close() }
        line.color = INK
        line.strokeWidth = 5f
        c.drawPath(arrow, line)
        fill.color = color
        c.drawPath(arrow, fill)
        c.restore()
    }

    private fun cap(c: Canvas, x: Float, y: Float, r: Float, color: Int, name: String, pressed: Boolean = false) {
        if (pressed) disc(c, x, y, r + 11f, color)
        disc(c, x, y, r + 4f, INK)
        val on = if (pressed) Color.WHITE else color
        disc(c, x, y, r, shade(on, 1f, .25f), shade(on, .86f))
        if (name == "≡") for (k in -1..1) box(c, x - r * .52f, y + k * r * .38f - r * .1f, x + r * .52f, y + k * r * .38f + r * .1f, r * .1f, INK)
        else words(c, name, x, y + r * .5f, r * 1.45f, INK, Paint.Align.CENTER, 2 * r)
    }

    /** As the pictures in the game (pkp_prompt_icons.cpp): the trigger lies across, on top; the grip stands at the inner side of the handle. */
    private fun symbol(c: Canvas, p: Part, right: Boolean) {
        val m = if (right) -1f else 1f
        val letter = if (right) "R" else "L"
        if (p == Part.STICK || p == Part.PRESS) c.scale(.8f, .8f) else if (p == Part.TRIGGER) c.scale(.9f, .9f)   // as large as a letter's disc
        when (p) {
            Part.STICK -> stick(c, 0f, 0f, p.color, 0f, 0f, false)
            Part.PRESS -> {
                stick(c, 0f, 8f, p.color, 0f, 0f, false)
                val arrow = Path().apply { moveTo(-15f, -22f); lineTo(15f, -22f); lineTo(0f, 0f); close(); addRect(RectF(-6f, -42f, 6f, -20f), Path.Direction.CW) }
                line.color = INK
                line.strokeWidth = 8f
                c.drawPath(arrow, line)
                fill.color = Color.WHITE
                c.drawPath(arrow, fill)
            }
            Part.GRIP -> {
                solid(c, rounded(4f * m, -24f, 36f * m, 28f, 11f), -24f, 28f, p.color)
                solid(c, rounded(-30f * m, -40f, 10f * m, 40f, 19f), -40f, 40f, 0xFFECF0F7.toInt())
                words(c, letter, -10f * m, 13f, 36f, INK, Paint.Align.CENTER, 40f)
            }
            Part.TRIGGER, Part.LIFT -> {
                c.save()
                if (p == Part.LIFT) {
                    c.translate(0f, 12f)
                    c.scale(.82f, .82f)
                }
                val whole = rounded(-31f, -40f, 31f, 40f, 19f)
                solid(c, whole, -40f, 40f, 0xFFECF0F7.toInt())
                c.save()   // its upper part is the trigger
                c.clipPath(whole)
                fill.color = INK
                c.drawRect(-40f, -40f, 40f, -5f, fill)
                glow.shader = LinearGradient(0f, -40f, 0f, -9f, shade(p.color, 1f, .22f), shade(p.color, .88f), Shader.TileMode.CLAMP)
                c.drawRect(-40f, -40f, 40f, -9f, glow)
                c.restore()
                words(c, letter, 0f, 30f, 36f, INK, Paint.Align.CENTER, 40f)
                c.restore()
                if (p != Part.LIFT) return
                val finger = Path().apply { moveTo(-34f, -34f); lineTo(22f, -42f) }   // the finger, off it
                line.color = INK
                line.strokeWidth = 25f
                c.drawPath(finger, line)
                line.color = 0xFFECF0F7.toInt()
                line.strokeWidth = 17f
                c.drawPath(finger, line)
            }
            else -> cap(c, 0f, 0f, 31f, p.color, name(p, right))
        }
    }

    /** Words with their middle at `y`: on one line, else on two, made smaller only when that is not enough. */
    private fun block(c: Canvas, t: String, x: Float, y: Float, room: Float, size: Float, align: Paint.Align = Paint.Align.CENTER, color: Int = Color.WHITE) {
        text.textSize = size
        val cuts = t.indices.filter { (t[it] == ' ' && t.getOrNull(it + 1) !in listOf('/', ':')) || t[it] == '/' || t[it] == '：' }.map { it + 1 }.filter { it < t.length }
            .ifEmpty { if (t.any { it.code >= 0x3000 }) listOf((t.length + 1) / 2) else emptyList() }   // Chinese and Japanese have no spaces
        val cut = cuts.minByOrNull { maxOf(text.measureText(t.substring(0, it).trim()), text.measureText(t.substring(it))) }
        if (text.measureText(t) <= room || cut == null) return words(c, t, x, y + size * .35f, size, color, align, room)
        val fit = minOf(size, size * room / maxOf(text.measureText(t.substring(0, cut).trim()), text.measureText(t.substring(cut))))   // both lines alike
        words(c, t.substring(0, cut).trim(), x, y - fit * .2f, fit, color, align, room)
        words(c, t.substring(cut), x, y + fit * .88f, fit, color, align, room)
    }

    /** One line, made smaller when it is longer than `room`. */
    private fun words(c: Canvas, t: String, x: Float, y: Float, size: Float, color: Int, align: Paint.Align, room: Float) {
        text.textSize = size
        val w = text.measureText(t)
        if (w > room) text.textSize = size * room / w
        text.color = color
        text.textAlign = align
        c.drawText(t, x, y, text)
    }

    companion object {
        private const val HOLD = 2; private const val MENU = 3; private const val TALK = 4; private const val FOOD = 6; private const val WATER = 7                    // xr_pad.h Doing; 0 walking, 1 a hand is on a block
        private const val SCREEN = 0; private const val STAGE = 1; private const val THIRD = 2; private const val TABLE = 4   // vr::View; 3 first person
        private val TIPS = listOf(R.string.vr_tip_help, R.string.vr_tip_grips, R.string.vr_tip_run, R.string.vr_tip_view)   // xr_session.h kTips
        const val BELOW_SHEET = 110f                                                          // the sheet of all buttons is 1010 high, the other pages 900: what lies below is drawn as if all were
        val PADS = Rect(1000, 1010, 1600, 1410)                                                // xr_session.h kPadW, kPadH
        private const val BUTTONS = 1; private const val SETTINGS = 2; private const val LOADING = 3          // xr_tips.h Sheet
        private const val MISSING = 18                                                        // xr_tips.h Lessons::kLines + 1: no controller is awake, then without the left one, without the right one, then the game is paused
        private const val OPTION = 32                                                         // tiles: from here on the settings, three for each
        private const val ROW = 92f                                                          // of the settings
        private const val SIZE = 52f                                                         // on the sheet 1.5 degrees a line
        private val INK = 0xFF10141C.toInt()
        private val CARD = 0xFF161B26.toInt()
        private val CHIP = 0xFF263044.toInt()
        private val CHOSEN = 0xFF1F6FD0.toInt()
        private val GREY = 0xFF7C8596.toInt()

        private val INPUTS = listOf(   // xr_buttons.h In, in its order; the roles of a right-handed player
            Hand.ACTS to Part.LOWER, Hand.ACTS to Part.UPPER, Hand.WALKS to Part.LOWER, Hand.WALKS to Part.UPPER, Hand.WALKS to Part.PRESS, Hand.ACTS to Part.PRESS,
            Hand.WALKS to Part.TRIGGER, Hand.ACTS to Part.TRIGGER, Hand.WALKS to Part.GRIP, Hand.ACTS to Part.GRIP,
        )

        // What the game's buttons are for, by xr_buttons.h kOutNames. A thing without a word is not told: the rare ones.
        private val WORDS = mapOf(
            0 /* a */ to Use(R.string.vr_pad_interact, R.string.vr_do_place, R.string.vr_do_ok, R.string.vr_do_continue, R.string.vr_do_eat),
            1 /* b */ to Use(0, R.string.vr_do_let_go, R.string.vr_do_back, 0, R.string.vr_do_let_go),
            2 /* x */ to Use(R.string.vr_pad_bag, R.string.vr_pad_bag, 0, 0, R.string.vr_pad_bag),
            3 /* y */ to Use(R.string.vr_pad_pick_up, R.string.vr_pad_pick_up, 0, 0, R.string.vr_pad_pick_up),
            4 /* lstick */ to Use(R.string.vr_do_run, R.string.vr_do_run, 0, 0, R.string.vr_do_run),
            6 /* l */ to Use(R.string.vr_pad_moves, R.string.vr_pad_moves, R.string.vr_do_page, 0, R.string.vr_pad_moves),
            7 /* r */ to Use(R.string.vr_pad_jump, R.string.vr_pad_jump, R.string.vr_do_page, 0, R.string.vr_pad_jump),
            8 /* zl */ to Use(R.string.vr_pad_focus, 0, 0, 0, 0),
            9 /* zr */ to Use(R.string.vr_pad_use_move, R.string.vr_pad_use_move, 0, 0, R.string.vr_pad_use_move),
            11 /* minus */ to Use(R.string.vr_photo, R.string.vr_photo, 0, 0, R.string.vr_photo),
            12 /* left */ to Use(0, R.string.vr_do_turn, 0, 0, 0),
            13 /* up */ to Use(R.string.vr_pad_follow, 0, 0, 0, 0),
            14 /* right */ to Use(0, R.string.vr_do_turn, 0, 0, 0),
            15 /* down */ to Use(R.string.vr_pad_emotes, R.string.vr_do_turn, 0, 0, 0),
            18 /* no button of the game: the headset's own flight */ to Use(R.string.vr_do_fly, 0, 0, 0, 0),
        )

        // not in the table of buttons
        private val FIXED = listOf(
            Triple(Hand.WALKS, Part.STICK, Use(R.string.vr_pad_walk, R.string.vr_pad_walk, R.string.vr_do_move, 0, R.string.vr_pad_walk)),
            Triple(Hand.ACTS, Part.STICK, Use(R.string.vr_pad_look, R.string.vr_pad_look, 0, 0, R.string.vr_pad_look)),
            Triple(Hand.ACTS, Part.PRESS, Use(R.string.vr_do_next, R.string.vr_do_next, 0, 0, R.string.vr_do_next)),
            Triple(Hand.LEFT, Part.MENU, Use(R.string.vr_pad_menu, R.string.vr_pad_menu, R.string.vr_pad_menu, 0, R.string.vr_pad_menu)),
            Triple(Hand.ACTS, Part.LIFT, Use(R.string.vr_do_lift, R.string.vr_do_lift, 0, 0, R.string.vr_do_lift)),
        )

        private val LOOKS = mapOf(STAGE to R.string.vr_look_stage, THIRD to R.string.vr_look_behind)   // the camera stick, to the sides and up and down

        private val GESTURES = listOf(Gesture(Part.GRIP, R.string.vr_world, STAGE, TABLE), Gesture(Part.GRIP, R.string.vr_screen, SCREEN))

        private val RETURN = Gesture(Part.PRESS, R.string.vr_line_back)   // told in its line, not on the sheet

        private val LINES = listOf(   // xr_tips.h Lessons, in its order
            Line(R.string.vr_pad_walk, R.string.vr_line_walk), Line(R.string.vr_pad_interact, R.string.vr_line_talk, Line(R.string.vr_pad_jump)),
            Line(R.string.vr_do_lift, R.string.vr_line_point, Line(R.string.vr_pad_pick_up, R.string.vr_close_right)), Line(R.string.vr_do_place),
            Line(R.string.vr_pad_bag, then = Line(R.string.vr_pad_menu, R.string.vr_line_all)),
            Line(R.string.vr_pad_look), Line(R.string.vr_world), Line(R.string.vr_pad_look, R.string.vr_line_side), Line(R.string.vr_pad_look, R.string.vr_line_higher),
            Line(R.string.vr_pad_interact, R.string.vr_line_talk), Line(R.string.vr_do_eat), Line(R.string.vr_pad_bag, R.string.vr_line_full), Line(R.string.vr_pad_menu, R.string.vr_line_view),
            Line(R.string.vr_pad_use_move, R.string.vr_line_table), Line(R.string.vr_do_fly, R.string.vr_line_fly),
            Line(R.string.vr_line_back), Line(R.string.vr_pad_menu, R.string.vr_line_follow),
        )

        // what a tile does: xr_guide.cpp Session::act
        private val VIEWS = listOf(Tile(1, R.string.ui_set_vr_mode_screen), Tile(2, R.string.ui_set_vr_view_stage), Tile(3, R.string.ui_set_vr_view_behind), Tile(4, R.string.ui_set_vr_view_first, experimental = true), Tile(TABLE + 1, R.string.vr_view_table, experimental = true))
        private val TILES = listOf(Tile(6, R.string.vr_front), Tile(7, R.string.vr_photo, false), Tile(8, R.string.vr_pad_emotes, false), Tile(9, R.string.vr_pad_follow, false), Tile(10, R.string.vr_settings))
        private val BELOW = listOf(Tile(11, R.string.vr_do_back), Tile(13, R.string.vr_again), Tile(12, R.string.vr_more))

        private val OPTIONS = listOf(   // nxrt/vr.h Opt, in its order
            Option(R.string.ui_set_vr_turn, listOf("30°", "45°", R.string.ui_set_vr_turn_smooth)),
            Option(R.string.vr_opt_edges, listOf(R.string.ui_off, R.string.ui_set_vr_vignette_medium, R.string.ui_set_vr_vignette_strong)),
            Option(R.string.vr_opt_hand, listOf(R.string.vr_opt_right, R.string.vr_opt_left)),
            Option(R.string.vr_opt_hints, listOf(R.string.vr_opt_learned, R.string.vr_opt_always, R.string.vr_opt_never)),
            Option(R.string.vr_opt_size, listOf(R.string.vr_opt_normal, R.string.vr_opt_large, R.string.vr_opt_largest)),
            Option(R.string.vr_opt_away, listOf(R.string.vr_opt_near, R.string.vr_opt_normal, R.string.vr_opt_far)),
            Option(R.string.ui_set_vr_sharp, listOf(R.string.vr_opt_fast, R.string.vr_opt_balanced, R.string.vr_opt_sharp)),
            Option(R.string.vr_opt_follow, listOf(R.string.vr_opt_asked, R.string.vr_opt_auto)),
        )
    }
}

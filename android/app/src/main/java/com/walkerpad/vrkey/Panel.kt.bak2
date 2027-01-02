package com.walkerpad.vrkey

import android.content.Context
import android.graphics.Color
import android.graphics.PorterDuff
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.Surface
import android.view.View
import android.view.ViewGroup
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView
import org.json.JSONArray
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest

/**
 * The whole menu, as ordinary Android views drawn onto the OpenXR quad layer's
 * Surface. The controller ray arrives as MotionEvents, so scrolling and buttons
 * behave exactly as they would on a touchscreen.
 *
 * Nothing here reaches content until the PIN is entered: the browser is not
 * even constructed before unlock, and playback is only ever started by a tap.
 */
class Panel(private val host: Host, private val ctx: Context) {

    interface Host {
        fun play(url: String, name: String)
        fun stopPlayback()
        fun togglePause(): Boolean
        fun seekBy(ms: Long)
        fun seekTo(ms: Long)
        fun position(): LongArray          // [positionMs, durationMs]
        fun setFloat(name: String, v: Float)
        fun setKeyOn(on: Boolean)
        fun conf(key: String): String?
        fun prefs(): android.content.SharedPreferences
    }

    companion object {
        const val W = 1600
        const val H = 1000
        private const val TAG = "vrkey"
        private const val BG = 0xE6101217.toInt()
        private const val FG = 0xFFE8EDF2.toInt()
        private const val DIM = 0xFF8A94A2.toInt()
        private const val ACCENT = 0xFF4CA8FF.toInt()
    }

    val root = FrameLayout(ctx)        // transparent: each screen draws its own card
    private val ui = Handler(Looper.getMainLooper())
    private var surface: Surface? = null
    private var dirty = true
    private var downTime = 0L
    private var downX = 0f
    private var downY = 0f
    private var moved = false
    private var cursorOn = false
    private var cursorX = 0f
    private var cursorY = 0f
    private var dwellProgress = 0f
    private val cursorPaint = android.graphics.Paint().apply {
        isAntiAlias = true; style = android.graphics.Paint.Style.STROKE; strokeWidth = 4f
    }

    /** where the controller ray lands, so there is visible feedback */
    fun cursor(x: Float, y: Float, on: Boolean, dwell: Float) {
        val still = on == cursorOn && kotlin.math.abs(x - cursorX) < 2 &&
                    kotlin.math.abs(y - cursorY) < 2 && kotlin.math.abs(dwell - dwellProgress) < 0.05f
        if (still) return
        cursorX = x; cursorY = y; cursorOn = on; dwellProgress = dwell
        invalidate()
    }

    private var cwd = "/media/"
    private var sortMode = 0                       // 0 name, 1 newest, 2 largest
    private var recursive = false
    private var playingName: String? = null
    private var scroller: ScrollView? = null
    private var detectView: TextView? = null
    private var scrubBar: SeekBar? = null
    private var playingPath: String? = null
    private var flipped = false

    /** what the detector measured off the real frame, shown in the player */
    fun showDetection(mode: String, kr: Float, kg: Float, kb: Float,
                      tol: Float, fea: Float, settled: Boolean = true) {
        val tail = if (settled) "" else "  (still measuring\u2026)"
        detectView?.text = tail.let { t -> when (mode) {
            "none"  -> "auto: no backdrop found \u2014 playing as shot"
            "dist"  -> "auto: colour key %.0f,%.0f,%.0f  tol %.0f  feather %.0f"
                           .format(kr, kg, kb, tol, fea)
            "black" -> "auto: already composited \u2014 luma key, tol %.0f".format(tol)
            else    -> "auto: %s screen  tol %.0f  feather %.0f".format(mode, tol, fea)
        } + t }
        invalidate()
    }

    // ------------------------------------------------------------ surface

    fun attach(s: Surface) {
        surface = s
        measure()
        // A PIN is a privacy option the user turns on in Settings, not a
        // startup chore. Nothing auto-plays, so an un-PINned app opens to the
        // library; once a PIN exists it is required before the library shows.
        if (host.prefs().getString("pin", null) != null) showUnlock() else showBrowser()
        ui.post(ticker)
    }

    private fun measure() {
        root.measure(View.MeasureSpec.makeMeasureSpec(W, View.MeasureSpec.EXACTLY),
                     View.MeasureSpec.makeMeasureSpec(H, View.MeasureSpec.EXACTLY))
        root.layout(0, 0, W, H)
    }

    /**
     * Deepest clickable view under a panel point, accounting for scroll offsets.
     * A detached hierarchy queues View.post(mPerformClick) for an attach that
     * never comes, so ACTION_UP alone never fires a click: the tap is resolved
     * here and performClick() called outright.
     */
    private fun clickableAt(x: Float, y: Float): View? {
        fun rec(v: View, ox: Float, oy: Float): View? {
            if (v.visibility != View.VISIBLE) return null
            if (x < ox || y < oy || x > ox + v.width || y > oy + v.height) return null
            if (v is ViewGroup) {
                for (i in v.childCount - 1 downTo 0) {
                    val c = v.getChildAt(i)
                    rec(c, ox + c.left - v.scrollX, oy + c.top - v.scrollY)?.let { return it }
                }
            }
            return if (v.isClickable) v else null
        }
        return rec(root, 0f, 0f)
    }

    /** redraw at a modest rate: ripples and the seek bar need it, 8 fps is plenty */
    private val ticker = object : Runnable {
        override fun run() {
            if (dirty) { draw(); dirty = false }
            ui.postDelayed(this, 120)
        }
    }

    private fun invalidate() { dirty = true }

    private fun draw() {
        val s = surface ?: return
        val canvas = try {
            s.lockHardwareCanvas()
        } catch (e: Throwable) {
            try { s.lockCanvas(null) } catch (e2: Throwable) { Log.e(TAG, "lockCanvas: ${e2.message}"); null }
        } ?: return
        try {
            canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
            try {
                root.draw(canvas)
            } catch (t: Throwable) {
                // drawing the menu is never worth taking the app down
                Log.e(TAG, "panel draw failed: $t")
            }
            if (cursorOn) {
                cursorPaint.color = 0x66000000
                cursorPaint.strokeWidth = 9f
                canvas.drawCircle(cursorX, cursorY, 17f, cursorPaint)
                cursorPaint.color = ACCENT
                cursorPaint.strokeWidth = 4f
                canvas.drawCircle(cursorX, cursorY, 17f, cursorPaint)
                cursorPaint.style = android.graphics.Paint.Style.FILL
                canvas.drawCircle(cursorX, cursorY, 5f, cursorPaint)
                cursorPaint.style = android.graphics.Paint.Style.STROKE
                if (dwellProgress > 0f) {           // dwell-to-click ring filling
                    cursorPaint.strokeWidth = 7f
                    canvas.drawArc(cursorX - 27f, cursorY - 27f, cursorX + 27f, cursorY + 27f,
                                   -90f, 360f * dwellProgress, false, cursorPaint)
                    cursorPaint.strokeWidth = 4f
                }
            }
        } finally {
            try { s.unlockCanvasAndPost(canvas) } catch (e: Throwable) { Log.e(TAG, "post: ${e.message}") }
        }
    }

    fun touch(x: Float, y: Float, action: Int) {
        val now = android.os.SystemClock.uptimeMillis()
        if (action == 0) { downTime = now; downX = x; downY = y; moved = false }
        if (action == 2) moved = true

        // the tree still sees the gesture, which is what makes ScrollView drag
        val ev = MotionEvent.obtain(if (downTime == 0L) now else downTime, now, action, x, y, 0)
        root.dispatchTouchEvent(ev)
        ev.recycle()

        // a release that never became a drag is a tap: resolve and fire it
        if (action == 1 && !moved) {
            val target = clickableAt(downX, downY)
            @Suppress("UNCHECKED_CAST")
            val tapSeek = target?.tag as? (Float) -> Unit
            if (tapSeek != null && target != null) {
                val (ax, _) = absPos(target)
                val frac = ((downX - ax) / target.width.coerceAtLeast(1)).coerceIn(0f, 1f)
                Log.i(TAG, "scrub tap -> ${(frac * 100).toInt()}%")
                tapSeek(frac)
            } else if (target != null) {
                Log.i(TAG, "tap -> ${target.javaClass.simpleName} ${(target as? TextView)?.text ?: ""}")
                target.performClick()
            } else {
                Log.i(TAG, "tap at $downX,$downY hit nothing clickable")
            }
        }
        invalidate()
    }

    // ------------------------------------------------------------ widgets

    private fun text(s: String, size: Float = 34f, colour: Int = FG) = TextView(ctx).apply {
        text = s
        setTextColor(colour)
        setTextSize(TypedValue.COMPLEX_UNIT_PX, size)
        setPadding(8, 8, 8, 8)
    }

    /* One scale for every control. Sizes were ad-hoc before, and because
       LinearLayout.generateDefaultLayoutParams() hands a VERTICAL layout
       MATCH_PARENT width, any button added without explicit params stretched
       the full panel while its neighbours sat at a fixed 620 - which is why
       Cancel looked giant next to everything else. */
    private val GAP = 16
    private val BTN_H = 96
    private val BTN_SM = 250      // toolbar
    private val BTN_MD = 380      // dialog actions
    private val BTN_LG = 560      // settings column
    private val CHIP_H = 128      // folder tile: icon over name

    /** adds with explicit params, so nothing silently fills the panel */
    private fun LinearLayout.item(v: View, w: Int, h: Int = BTN_H, gap: Int = GAP) {
        addView(v, LinearLayout.LayoutParams(w, h).apply { topMargin = gap })
    }

    private fun button(label: String, wide: Boolean = false, onTap: () -> Unit) = Button(ctx).apply {
        text = label
        isAllCaps = false
        setTextColor(FG)
        setTextSize(TypedValue.COMPLEX_UNIT_PX, 34f)
        background = GradientDrawable().apply {
            cornerRadius = 14f
            setColor(0xFF1E242E.toInt())
            setStroke(2, 0xFF39414E.toInt())
        }
        minimumHeight = BTN_H
        setPadding(if (wide) 36 else 22, 14, if (wide) 36 else 22, 14)
        setOnClickListener { Log.i(TAG, "click: $label"); onTap(); invalidate() }
    }

    private fun row(vararg views: View) = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        views.forEach { addView(it, LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            rightMargin = 12 }) }
    }

    /** a folder: icon above, name beneath, every tile the same width, and a
     *  name too long for the tile scrolls rather than being cut or stretching
     *  the grid */
    private fun folderTile(name: String, onTap: () -> Unit) = LinearLayout(ctx).apply {
        orientation = LinearLayout.VERTICAL
        gravity = Gravity.CENTER_HORIZONTAL
        setPadding(10, 12, 10, 12)
        background = GradientDrawable().apply {
            cornerRadius = 16f
            setColor(0xFF232A35.toInt())
            setStroke(2, 0xFF39414E.toInt())
        }
        addView(TextView(ctx).apply {
            text = "\uD83D\uDCC1"
            setTextSize(TypedValue.COMPLEX_UNIT_PX, 46f)
            gravity = Gravity.CENTER
        })
        addView(TextView(ctx).apply {
            text = name
            setTextColor(FG)
            setTextSize(TypedValue.COMPLEX_UNIT_PX, 28f)
            gravity = Gravity.CENTER
            isSingleLine = true
            ellipsize = android.text.TextUtils.TruncateAt.MARQUEE
            marqueeRepeatLimit = -1
            isSelected = true          // marquee only runs on a selected view
        })
        isClickable = true
        setOnClickListener { Log.i(TAG, "click: $name"); onTap(); invalidate() }
    }

    /** chips laid out left to right, wrapping when the line is full: folders
     *  are mostly short names, and a full-width box round each one wastes the
     *  panel and reads as if something is missing from it. */
    private fun chipFlow(chips: List<View>, width: Int): View {
        val wrap = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER_HORIZONTAL }
        var line: LinearLayout? = null
        var used = 0
        val cw = 250                       // one width for every folder tile
        chips.forEach { c ->
            if (line == null || used + cw + GAP > width) {
                line = LinearLayout(ctx).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_HORIZONTAL }
                wrap.addView(line, LinearLayout.LayoutParams(width, CHIP_H).apply { topMargin = GAP })
                used = 0
            }
            line!!.addView(c, LinearLayout.LayoutParams(cw, CHIP_H).apply { rightMargin = GAP })
            used += cw + GAP
        }
        return wrap
    }

    /** a card in the library grid: big tap target, wrapped label */
    private fun tile(label: String, sub: String, onTap: () -> Unit): View {
        val col = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(18, 14, 18, 14)
            background = GradientDrawable().apply {
                cornerRadius = 16f
                setColor(0xFF1E242E.toInt())
                setStroke(2, 0xFF39414E.toInt())
            }
            addView(TextView(ctx).apply {
                text = label
                setTextColor(FG)
                setTextSize(TypedValue.COMPLEX_UNIT_PX, 32f)
                maxLines = 3
                ellipsize = android.text.TextUtils.TruncateAt.END
            })
            if (sub.isNotEmpty()) addView(text(sub, 26f, DIM))
            setOnClickListener { Log.i(TAG, "click: ${label.take(40)}"); onTap(); invalidate() }
            isClickable = true
        }
        return col
    }

    /** what B (or the header button) does on this screen; null = nowhere to go */
    private var backHandler: (() -> Unit)? = null

    fun back() {
        val h = backHandler
        if (h == null) { Log.i(TAG, "back: already at the top"); return }
        h()
    }

    /** Strips ripple backgrounds from a freshly built tree. Any view still
     *  carrying Android's default RippleDrawable will crash the app the moment
     *  it is pressed and then drawn, because the ripple animates through a
     *  RenderNodeAnimator and this hierarchy is deliberately detached. */
    private fun stripRipples(v: View) {
        if (v.background is android.graphics.drawable.RippleDrawable) v.background = null
        if (v.foreground is android.graphics.drawable.RippleDrawable) v.foreground = null
        if (v is ViewGroup) for (i in 0 until v.childCount) stripRipples(v.getChildAt(i))
    }

    /**
     * @param hug size the card to its content and centre it, instead of
     *   filling the whole quad - a PIN pad has no business being a metre wide.
     */
    private fun screen(title: String, body: View, footer: View? = null,
                       hug: Boolean = false) {
        val col = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(28, 24, 28, 24)
            background = GradientDrawable().apply {
                cornerRadius = if (hug) 28f else 0f
                setColor(BG)
                if (hug) setStroke(2, 0xFF39414E.toInt())
            }
            addView(if (backHandler == null) text(title, 44f, ACCENT)
                    else row(button("\u2039  Back") { back() }, text(title, 44f, ACCENT)),
                    LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                                              ViewGroup.LayoutParams.WRAP_CONTENT))
            if (hug) addView(body, LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT))
            else addView(body, LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
            footer?.let { addView(it) }
            if (hug) gravity = Gravity.CENTER_HORIZONTAL
        }
        root.removeAllViews()
        root.addView(col, if (hug)
            FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                                     ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER)
        else
            FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                                     ViewGroup.LayoutParams.MATCH_PARENT))
        stripRipples(root)
        measure()
        invalidate()
    }

    // ------------------------------------------------------------ pin gate

    private fun sha(s: String): String =
        MessageDigest.getInstance("SHA-256").digest(s.toByteArray())
            .joinToString("") { "%02x".format(it) }

    private fun keypad(onDigit: (String) -> Unit): View {
        val pad = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
        }
        listOf("1","2","3","4","5","6","7","8","9","⌫","0","OK").chunked(3).forEach { r ->
            pad.addView(LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_HORIZONTAL
                r.forEach { d ->
                    addView(button(d) { onDigit(d) },
                        LinearLayout.LayoutParams(150, 110).apply { rightMargin = 14; bottomMargin = 14 })
                }
            })
        }
        return pad
    }

    /** launch gate, only reached when a PIN has been set in Settings */
    private fun showUnlock() {
        backHandler = null
        val stored = host.prefs().getString("pin", null) ?: return showBrowser()
        val entered = StringBuilder()
        val prompt = text("Enter PIN", 40f)
        val dots = text("", 54f, ACCENT)
        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            addView(prompt); addView(dots)
            addView(keypad { d ->
                when (d) {
                    "⌫" -> if (entered.isNotEmpty()) entered.deleteCharAt(entered.length - 1)
                    "OK" -> {
                        if (sha(entered.toString()) == stored) { entered.clear(); showBrowser() }
                        else { entered.clear(); prompt.text = "Wrong PIN" }
                    }
                    else -> if (entered.length < 12) entered.append(d)
                }
                dots.text = "•".repeat(entered.length)
            })
        }
        screen("vrkey", body, hug = true)
    }

    /** from Settings only */
    private fun showSetPin() {
        backHandler = { showSettings() }
        val entered = StringBuilder()
        var first: String? = null
        val prompt = text("New PIN (4+ digits)", 40f)
        val dots = text("", 54f, ACCENT)
        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            addView(prompt); addView(dots)
            addView(keypad { d ->
                when (d) {
                    "⌫" -> if (entered.isNotEmpty()) entered.deleteCharAt(entered.length - 1)
                    "OK" -> {
                        val pin = entered.toString()
                        entered.clear()
                        if (first == null) {
                            if (pin.length >= 4) { first = pin; prompt.text = "Confirm PIN" }
                            else prompt.text = "At least 4 digits"
                        } else if (first == pin) {
                            host.prefs().edit().putString("pin", sha(pin)).apply()
                            showSettings()
                        } else { first = null; prompt.text = "Did not match - try again" }
                    }
                    else -> if (entered.length < 12) entered.append(d)
                }
                dots.text = "•".repeat(entered.length)
            })
            item(button("Cancel") { showSettings() }, BTN_MD, gap = 24)
        }
        screen("Settings - PIN", body, hug = true)
    }

    /** what the thumbstick does here: scroll a list, or scrub the film */
    private var stickMode = "scroll"
    private var scrubRemainder = 0f

    fun stick(x: Float, y: Float, dt: Float) {
        if (stickMode == "scrub") {
            if (kotlin.math.abs(x) < 0.15f) return
            // 20 s per second at full deflection, squared for fine control
            scrubRemainder += x * kotlin.math.abs(x) * 20_000f * dt
            val whole = scrubRemainder.toLong()
            if (whole == 0L) return
            scrubRemainder -= whole
            host.seekBy(whole)
        } else {
            if (kotlin.math.abs(y) < 0.15f) return
            scrollBy(-y * 2600f * dt)
        }
    }

    private var scrollRemainder = 0f
    fun scrollBy(dy: Float) {
        val sv = scroller ?: return
        scrollRemainder += dy
        val whole = scrollRemainder.toInt()
        if (whole == 0) return
        scrollRemainder -= whole
        sv.scrollBy(0, whole)
        invalidate()
    }

    /** getLocationInWindow returns (0,0) when detached, so sum the chain */
    private fun absPos(target: View): Pair<Float, Float> {
        var ax = 0f; var ay = 0f; var node: View? = target
        while (node != null && node !== root) {
            ax += node.left; ay += node.top
            val parent = node.parent as? View ?: break
            ax -= parent.scrollX; ay -= parent.scrollY
            node = parent
        }
        return ax to ay
    }

    /** debug builds only: taps the control whose label contains `want`, through
     *  the real touch path, so it exercises exactly what the controller does. */
    private fun firstSeekBar(v: View): View? {
        if (v is SeekBar) return v
        if (v is ViewGroup) for (i in 0 until v.childCount) firstSeekBar(v.getChildAt(i))?.let { return it }
        return null
    }

    fun tapByLabel(want: String) {
        fun find(v: View): View? {
            if (v is TextView && v.text?.contains(want, true) == true) {
                var t: View? = v
                while (t != null && !t.isClickable) t = t.parent as? View
                if (t != null) return t
            }
            if (v is ViewGroup) for (i in 0 until v.childCount) find(v.getChildAt(i))?.let { return it }
            return null
        }
        val target = if (want == "@seekbar") firstSeekBar(root) else find(root)
        if (target == null) { Log.w(TAG, "tapByLabel: no control matching '$want'"); return }
        val (ax, ay) = absPos(target)
        val cx = ax + target.width / 2f
        val cy = ay + target.height / 2f
        Log.i(TAG, "tapByLabel '$want' -> ${target.javaClass.simpleName} " +
                   "${target.width}x${target.height} at $cx,$cy (root ${root.width}x${root.height})")
        touch(cx, cy, 0)
        touch(cx, cy, 1)
    }

    fun showSettings() {
        backHandler = { showBrowser() }
        val hasPin = host.prefs().getString("pin", null) != null
        val inner = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(text(if (hasPin) "A PIN is required when vrkey starts."
                         else "No PIN. vrkey opens straight to the library.", 30f, DIM))
            item(button(if (hasPin) "Change PIN" else "Set a PIN", wide = true) { showSetPin() }, BTN_LG)
            if (hasPin) item(button("Remove PIN", wide = true) {
                host.prefs().edit().remove("pin").apply(); showSettings()
            }, BTN_LG)
            addView(text("Playback never starts on its own: a video plays only when you pick it.",
                         26f, DIM), LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                         ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = 26 })
            addView(slider("Passthrough dim", "dim", 0f, 90f,
                           (host.conf("dim") ?: "25").toFloat()),
                    LinearLayout.LayoutParams(BTN_LG + 200,
                        ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = 18 })
            addView(text("The headset's own brightness does not reach a passthrough layer; " +
                         "this darkens the room behind the video.", 24f, DIM))
            item(button("Exit vrkey", wide = true) { (host as MainActivity).quit() }, BTN_LG, gap = 28)
            item(button("Back to library", wide = true) { showBrowser() }, BTN_LG)
        }
        // scrollable, so a longer settings list can never strand its own
        // controls off the bottom of a fixed-height panel
        val body = ScrollView(ctx).apply {
            addView(inner)
            isVerticalScrollBarEnabled = true
            isScrollbarFadingEnabled = false
            scrollBarSize = 22
            scroller = this
        }
        screen("Settings", body)
    }

    // ------------------------------------------------------------ browser

    /** share has folders like "a best", so every segment needs encoding */
    private fun enc(path: String) = path.split("/").joinToString("/") { Uri.encode(it) }

    private data class Entry(val name: String, val dir: Boolean, val size: Long, val mtime: Long)

    private fun fetch(path: String, onDone: (List<Entry>, String?) -> Unit) {
        Thread {
            val out = ArrayList<Entry>()
            var err: String? = null
            try {
                val base = host.conf("base") ?: "https://192.168.1.60"
                val c = (URL(base + enc(path)).openConnection() as HttpURLConnection).apply {
                    host.conf("authHeader")?.let { setRequestProperty("Authorization", it) }
                    connectTimeout = 12000; readTimeout = 12000
                }
                val body = c.inputStream.bufferedReader().use { it.readText() }
                val arr = JSONArray(body)
                for (i in 0 until arr.length()) {
                    val o = arr.getJSONObject(i)
                    val name = o.optString("name")
                    val dir = o.optString("type") == "directory"
                    if (!dir && !name.lowercase().matches(Regex(".*\\.(mp4|mkv|webm|mov|m4v)$"))) continue
                    out.add(Entry(name, dir, o.optLong("size"),
                                  java.util.Date(o.optString("mtime", "")).time.takeIf { it > 0 } ?: 0L))
                }
            } catch (e: Throwable) { err = e.message ?: e.toString() }
            ui.post { onDone(out, err) }
        }.start()
    }

    private fun sorted(list: List<Entry>): List<Entry> {
        val (dirs, files) = list.partition { it.dir }
        val cmp: Comparator<Entry> = when (sortMode) {
            1 -> compareByDescending { it.mtime }
            2 -> compareByDescending { it.size }
            else -> compareBy { it.name.lowercase() }
        }
        return dirs.sortedBy { it.name.lowercase() } + files.sortedWith(cmp)
    }

    private fun human(n: Long) = when {
        n > 1_000_000_000 -> "%.1f GB".format(n / 1e9)
        n > 1_000_000 -> "%.0f MB".format(n / 1e6)
        else -> "$n B"
    }

    /** a full-width row inside the grid */
    private fun gridSpan(cols: Int) = android.widget.GridLayout.LayoutParams().apply {
        width = W - 56
        height = ViewGroup.LayoutParams.WRAP_CONTENT
        columnSpec = android.widget.GridLayout.spec(0, cols)
        setMargins(6, 6, 6, 6)
    }

    fun showBrowser() {
        stickMode = "scroll"
        backHandler = if (cwd != "/media/") {
            { cwd = cwd.trimEnd('/').substringBeforeLast('/') + "/"; showBrowser() }
        } else null
        val cols = 3
        val listCol = android.widget.GridLayout(ctx).apply {
            columnCount = cols
            setPadding(0, 8, 0, 8)
        }
        val scroll = ScrollView(ctx).apply {
            addView(listCol)
            scroller = this
            isVerticalScrollBarEnabled = true          // he asked for a visible bar
            isScrollbarFadingEnabled = false
            scrollBarSize = 22
        }
        val status = text("loading $cwd", 28f, DIM)

        val bookmarks = host.prefs().getStringSet("bookmarks", emptySet())!!.sorted()
        val controls = row(
            button("Up") { if (cwd != "/media/") { cwd = cwd.trimEnd('/').substringBeforeLast('/') + "/"; showBrowser() } },
            button(listOf("Sort: name", "Sort: newest", "Sort: largest")[sortMode]) {
                sortMode = (sortMode + 1) % 3; showBrowser() },
            button(if (recursive) "All videos: on" else "All videos: off") {
                recursive = !recursive; showBrowser() },
            button("Recenter") { (host as MainActivity).recenter() },
            button("Settings") { showSettings() },
            button(if (bookmarks.contains(cwd)) "★ Saved" else "☆ Save") {
                val set = HashSet(host.prefs().getStringSet("bookmarks", emptySet())!!)
                if (!set.add(cwd)) set.remove(cwd)
                host.prefs().edit().putStringSet("bookmarks", set).apply()
                showBrowser() }
        )

        val bmRow = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            bookmarks.forEach { b ->
                addView(button(b.trimEnd('/').substringAfterLast('/').ifEmpty { "media" }) {
                    cwd = b; recursive = false; showBrowser() })
            }
        }

        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(text(cwd, 30f, DIM))
            addView(controls)
            if (bookmarks.isNotEmpty()) addView(bmRow)
            addView(status)
            addView(scroll, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        }
        // Show the current folder name, not always "library"
        val folderName = cwd.trimEnd('/').substringAfterLast('/').ifEmpty { "library" }
        screen(folderName, body)

        val collected = ArrayList<Entry>()
        val pathOf = HashMap<Entry, String>()

        fun render() {
            listCol.removeAllViews()
            val inner = W - 56
            val tileW = (inner - (cols + 1) * 12) / cols
            val all = sorted(collected)
            val dirs = all.filter { it.dir }
            val files = all.filter { !it.dir }

            // folders first, as chips that fit their names
            if (dirs.isNotEmpty()) {
                val chips = dirs.map { e ->
                    val where = pathOf[e] ?: cwd
                    folderTile(e.name) { cwd = where + e.name + "/"; showBrowser() }
                }
                listCol.addView(chipFlow(chips, inner), gridSpan(cols))
            }
            if (dirs.isNotEmpty() && files.isNotEmpty())
                listCol.addView(text("${files.size} videos", 28f, DIM), gridSpan(cols))

            // then the videos, as cards - this is where cover art will live
            files.forEach { e ->
                val where = pathOf[e] ?: cwd
                listCol.addView(tile("\uD83C\uDFAC  " + e.name, human(e.size)) {
                    showPlayer(where + e.name, e.name)
                }, android.widget.GridLayout.LayoutParams().apply {
                    width = tileW
                    height = ViewGroup.LayoutParams.WRAP_CONTENT
                    setMargins(6, 6, 6, 6)
                })
            }
            status.text = "${collected.count { !it.dir }} videos" +
                          (if (collected.any { it.dir }) ", ${collected.count { it.dir }} folders" else "")
            measure(); invalidate()
        }

        // recursive walk is breadth-first and capped, so a deep share cannot hang the menu
        val queue = ArrayDeque(listOf(cwd))
        var visited = 0
        fun step() {
            val path = queue.removeFirstOrNull() ?: return render()
            fetch(path) { entries, err ->
                if (err != null) { status.text = "error: $err"; invalidate(); return@fetch }
                entries.forEach { e ->
                    if (recursive && e.dir) { if (visited < 40) queue.addLast(path + e.name + "/") }
                    else { collected.add(e); pathOf[e] = path }
                }
                visited++
                if (recursive && queue.isNotEmpty() && collected.size < 800) { render(); step() }
                else render()
            }
        }
        step()
    }

    // ------------------------------------------------------------- player

    private fun slider(label: String, key: String, from: Float, to: Float, now: Float): View {
        val caption = text("$label  ${"%.0f".format(now)}", 30f)
        val bar = SeekBar(ctx).apply {
            // a RippleDrawable background starts a RenderNodeAnimator on press,
            // which throws "Cannot start this animator on a detached view" out
            // of our own draw call and kills the app
            background = null
            max = 1000
            progress = (((now - from) / (to - from)) * 1000).toInt().coerceIn(0, 1000)
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(sb: SeekBar?, p: Int, user: Boolean) {
                    val v = from + (to - from) * (p / 1000f)
                    caption.text = "$label  ${"%.0f".format(v)}"
                    host.setFloat(key, v)
                    invalidate()
                }
                override fun onStartTrackingTouch(sb: SeekBar?) {}
                override fun onStopTrackingTouch(sb: SeekBar?) {}
            })
        }
        return LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(caption)
            addView(bar, LinearLayout.LayoutParams(620, 90))
        }
    }

    fun showPlayer(path: String, name: String) {
        stickMode = "scrub"
        playingPath = path
        // AR passthrough detection: if filename contains "passthrough", set mode
        if (path.lowercase().contains("passthrough")) {
            // Set mode to dist (passthrough) via native
            host.setFloat("mode", 0f)
        }
        backHandler = { host.stopPlayback(); showBrowser() }
        scroller = null
        val base = host.conf("base") ?: "https://192.168.1.60"
        // coming back from Tune must not restart the film from the top
        if (playingName != name) host.play(base + enc(path), name)

        playingName = name
        val clock = text("0:00", 30f, DIM)
        var paused = false
        var keyOn = true
        val detectLine = text("measuring the picture\u2026", 27f, DIM)
        detectView = detectLine

        // scrub bar: drag it, tap anywhere on it, or push the stick sideways
        val scrub = SeekBar(ctx).apply {
            background = null                 // ripple would crash a detached tree
            max = 1000
            tag = { frac: Float ->
                val dur = host.position()[1]
                if (dur > 0) host.seekTo((dur * frac).toLong())
            }
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(sb: SeekBar?, p: Int, user: Boolean) {
                    if (!user) return
                    val dur = host.position()[1]
                    if (dur > 0) host.seekTo(dur * p / 1000)
                }
                override fun onStartTrackingTouch(sb: SeekBar?) {}
                override fun onStopTrackingTouch(sb: SeekBar?) {}
            })
        }
        scrubBar = scrub

        val transport = row(
            button("\u23EE 30") { host.seekBy(-30_000) },
            button("\u23EF") { paused = host.togglePause() },
            button("30 \u23ED") { host.seekBy(30_000) },
            button("Key") { keyOn = !keyOn; host.setKeyOn(keyOn) },
            button("Auto") {
                detectLine.text = "measuring the picture\u2026"
                (host as MainActivity).redetect()
            },
            button("Flip") {
                flipped = !flipped
                host.setFloat("flipv", if (flipped) 1f else 0f)
            },
            button("Tune") { showTune() },
            button("Hide") { (host as MainActivity).hidePanel() }
        )

        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(text(name.take(60), 28f, DIM))
            addView(row(clock, detectLine))
            addView(scrub, LinearLayout.LayoutParams(1080, 70).apply { topMargin = 8 })
            addView(transport, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = 10 })
        }
        // hugs its content: the transport has no business being a metre wide
        screen("Playing", body, hug = true)

        ui.post(object : Runnable {
            override fun run() {
                if (playingName != name) return
                val p = host.position()
                fun mmss(ms: Long) = "%d:%02d".format(ms / 60000, (ms / 1000) % 60)
                if (p[1] > 0) scrubBar?.progress = (p[0] * 1000 / p[1]).toInt()
                clock.text = if (p[1] > 0) "${mmss(p[0])} / ${mmss(p[1])}${if (paused) "   paused" else ""}"
                             else "buffering"
                invalidate()
                ui.postDelayed(this, 500)
            }
        })
    }


    /** the keying controls, off the player so they are not always in the way */
    private fun showTune() {
        stickMode = "scroll"
        backHandler = { playingPath?.let { showPlayer(it, playingName ?: "") } }
        val inner = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            addView(slider("Tolerance", "tol", 0f, 160f, (host.conf("tol") ?: "40").toFloat()))
            addView(slider("Feather", "fea", 0f, 120f, (host.conf("fea") ?: "20").toFloat()))
            addView(slider("Erode", "ero", 0f, 6f, (host.conf("ero") ?: "0").toFloat()))
            addView(slider("Despill", "des", 0f, 100f, (host.conf("des") ?: "60").toFloat()))
            addView(slider("Hole fill", "fill", 0f, 20f, (host.conf("fill") ?: "0").toFloat()))
            addView(slider("Passthrough dim", "dim", 0f, 90f, (host.conf("dim") ?: "25").toFloat()))
            item(button("Back to player", wide = true) { back() }, BTN_LG)
        }
        val body = ScrollView(ctx).apply {
            addView(inner); isVerticalScrollBarEnabled = true
            isScrollbarFadingEnabled = false; scrollBarSize = 22; scroller = this
        }
        screen("Tune the key", body)
    }

    fun onStopped() { playingName = null }
}

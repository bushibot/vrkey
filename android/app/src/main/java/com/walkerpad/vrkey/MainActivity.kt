package com.walkerpad.vrkey

import android.app.Activity
import android.content.Context
import android.graphics.SurfaceTexture
import android.os.Bundle
import android.util.Base64
import android.util.Log
import android.view.Surface
import android.widget.FrameLayout
import androidx.media3.common.MediaItem
import androidx.media3.datasource.DefaultHttpDataSource
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.source.ProgressiveMediaSource
import java.io.ByteArrayInputStream
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SSLContext
import javax.net.ssl.X509TrustManager

/**
 * Alpha player. The headset side is all native (OpenXR + GLES); this class
 * exists to own the decoder, because ExoPlayer handles HEVC profiles, Range
 * seeking and auth headers that would otherwise be hand-rolled against
 * AMediaCodec.
 *
 * Everything is overridable from adb so nothing has to be hardcoded:
 *   adb shell am start -n com.walkerpad.vrkey/.MainActivity \
 *       -e url  https://192.168.1.60/media/AR/clip.mp4 \
 *       -e user vr -e pass '...' \
 *       -e proj eq180 -e stereo lr -e mode black -e tol 40
 */
class MainActivity : Activity(), Panel.Host {

    private var native = 0L
    private var defaults: Map<String, String> = emptyMap()
    private var tapReceiver: android.content.BroadcastReceiver? = null
    private val ui = android.os.Handler(android.os.Looper.getMainLooper())
    private var playingUrl: String? = null
    private var panel: Panel? = null
    private var live: MutableMap<String, String> = HashMap()
    private var player: ExoPlayer? = null
    private var surfaceTexture: SurfaceTexture? = null
    @Volatile private var pendingSurface: Surface? = null

    companion object {
        const val TAG = "vrkey"
        init { System.loadLibrary("vrkeyplayer") }
    }

    private external fun nativeCreate(activity: Activity, cfg: String): Long
    private external fun nativeRun(handle: Long)
    private external fun nativeDestroy(handle: Long)
    private external fun nativeSetPlaying(handle: Long, on: Boolean)
    private external fun nativeShowPanel(handle: Long, on: Boolean)
    private external fun nativeRecenter(handle: Long)
    private external fun nativeRedetect(handle: Long)
    private external fun nativeSetConf(handle: Long, key: String, value: String)
    private external fun nativeSetPos(handle: Long, ms: Float)
    private external fun nativeSetFloat(handle: Long, name: String, v: Float)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // Launching from the headset's own library passes no extras, so fall
        // back to a config file in the app's private external dir:
        //   adb push vrkey.conf /sdcard/Android/data/com.walkerpad.vrkey/files/
        defaults = readConf()

        // NOTHING PLAYS ON LAUNCH. A url only starts playback when it is passed
        // explicitly as an intent extra, which is a developer action; a url in
        // vrkey.conf is only the browser's starting point. Opening the app from
        // the library must never put video in front of anyone.
        val url = intent.getStringExtra("url") ?: ""
        if (url.isEmpty() && defaults["url"] != null)
            Log.i(TAG, "conf url present but not auto-playing by design")
        val cfg = listOf(
            "url=$url",
            "proj=" + (opt("proj") ?: "eq180"),
            "stereo=" + (opt("stereo") ?: "lr"),
            "mode=" + (opt("mode") ?: "auto"),
            "tol=" + (opt("tol") ?: "40"),
            "fea=" + (opt("fea") ?: "20"),
            "ero=" + (opt("ero") ?: "0"),
            "dim=" + (opt("dim") ?: "4"),
            "des=" + (opt("des") ?: "5"),
            "fill=" + (opt("fill") ?: "0"),
            "aa=" + (opt("aa") ?: "1.5"),
            "key=" + (opt("key") ?: "110,143,175"),
            "tw=" + (opt("tw") ?: "8192"),
            "th=" + (opt("th") ?: "4096"),
            "out=" + (opt("out") ?: "alpha"),
            "test=" + (opt("test") ?: "0")
        ).joinToString(";")
        Log.i(TAG, "cfg $cfg")

        trustSelfSignedServer()

        if (0 != (applicationInfo.flags and android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE)) {
            // debug builds only: lets a tap be driven from adb while testing
            //   adb shell am broadcast -a com.walkerpad.vrkey.TAP --ef x 800 --ef y 120
            val filter = android.content.IntentFilter("com.walkerpad.vrkey.TAP")
            val rx = object : android.content.BroadcastReceiver() {
                override fun onReceive(c: android.content.Context?, i: android.content.Intent?) {
                    val label = i?.getStringExtra("label")
                    if (label != null) { panel?.tapByLabel(label); return }
                    val x = i?.getFloatExtra("x", -1f) ?: -1f
                    val y = i?.getFloatExtra("y", -1f) ?: -1f
                    if (x < 0 || y < 0) return
                    Log.i(TAG, "debug tap $x,$y")
                    panel?.touch(x, y, 0)
                    panel?.touch(x, y, 1)
                }
            }
            if (android.os.Build.VERSION.SDK_INT >= 33)
                registerReceiver(rx, filter, Context.RECEIVER_EXPORTED)
            else
                @Suppress("UnspecifiedRegisterReceiverFlag") registerReceiver(rx, filter)
            tapReceiver = rx
        }

        native = nativeCreate(this, cfg)
        if (native == 0L) { Log.e(TAG, "native create failed"); finish(); return }
        Thread({ nativeRun(native) }, "vrkey-xr").start()
    }

    /** Called from the render thread once the GL context and OES texture exist. */
    @Suppress("unused")
    fun onGlTextureReady(texId: Int) {
        Log.i(TAG, "GL texture $texId ready")
        val st = SurfaceTexture(texId)
        surfaceTexture = st
        val surface = Surface(st)
        pendingSurface = surface
        runOnUiThread { startPlayback(surface) }
    }

    /** Called from the render thread once the compositor hands back the quad
     *  layer's Surface; all view work then happens on the UI thread. */
    @Suppress("unused")
    fun onPanelSurface(surface: Surface) {
        runOnUiThread {
            val p = Panel(this, this)
            panel = p
            // Deliberately NOT added to the activity's window: the PICO shell
            // gives a VR activity no usable 2D window, and attaching made
            // Android's layout pass collapse every control to zero width, so
            // taps landed on views with no area. The tree stays detached and
            // laid out by hand; Panel performs the click itself, because a
            // detached View.post(mPerformClick) never runs.
            p.attach(surface)
            Log.i(TAG, "panel attached")
        }
    }

    /** Controller ray, already converted to panel pixels. */
    @Suppress("unused")
    fun onPanelTouch(x: Float, y: Float, action: Int) {
        val p = panel ?: return
        runOnUiThread { p.touch(x, y, action) }
    }

    /** ray position on the panel, from the render thread */
    @Suppress("unused")
    fun onPanelCursor(x: Float, y: Float, on: Boolean, dwell: Float) {
        val p = panel ?: return
        runOnUiThread { p.cursor(x, y, on, dwell) }
    }

    /** B / Y on the controller: back one screen */
    @Suppress("unused")
    fun onVrBack() {
        val p = panel ?: return
        runOnUiThread { p.back() }
    }

    /** raw thumbstick; the screen on show decides what the axes mean */
    @Suppress("unused")
    fun onPanelStick(x: Float, y: Float, dt: Float) {
        val p = panel ?: return
        runOnUiThread { p.stick(x, y, dt) }
    }

    /** A button on the left controller: pause/play during video */
    @Suppress("unused")
    fun onAButton() {
        val p = panel ?: return
        runOnUiThread {
            if (this.position()[1] > 0) {
                this.togglePause()
            }
        }
    }

    fun hidePanel() { if (native != 0L) nativeShowPanel(native, false) }

    fun recenter() { if (native != 0L) nativeRecenter(native) }

    fun redetect() { if (native != 0L) nativeRedetect(native) }

    /**
     * Projection, stereo packing and whether to key at all, taken from the
     * file name the way the web player does it. Without this every file used
     * the one global setting in vrkey.conf, so a FISHEYE180 file was being
     * rendered as equirect - wrong geometry across the whole view, whatever
     * the keying did. The frame detector then refines the key itself.
     */
    private fun configureForFile(path: String) {
        if (native == 0L) return
        val n = path.lowercase()
        val proj = when {
            Regex("mkx|fisheye|180x180").containsMatchIn(n) -> "fisheye180"
            Regex("360").containsMatchIn(n)                 -> "eq360"
            Regex("180").containsMatchIn(n)                 -> "eq180"
            else -> null
        }
        val stereo = when {
            Regex("[-_.]tb\\b|over.?under").containsMatchIn(n) -> "tb"
            Regex("sbs|[-_.]lr\\b|3dh").containsMatchIn(n)     -> "lr"
            else -> null
        }
        // one player for both: key only when the file looks like AR/passthrough
        // content, so an ordinary VR movie just plays as a normal dome
        // "pass-through" with a hyphen is common and the web player's own
        // pattern misses it, so vrspy files were being treated as plain VR
        val looksAR = Regex("(^|/)ar/").containsMatchIn(n) ||
                      Regex("pass.?through|chroma|alpha|green|_ar[_.]").containsMatchIn(n)
        /* Studios are consistent: the verdict settled on the last file from
           this folder is a far better starting point than the one global key
           in vrkey.conf, and it means the opening seconds are usually right
           before a single frame has been measured. */
        val folder = path.substringBeforeLast('/', "")
        val prior = prefs().getString("verdict:$folder", null)
        if (prior != null) {
            val f = prior.split(",")
            if (f.size >= 6) {
                nativeSetConf(native, "mode", f[0])
                nativeSetConf(native, "tol", f[1])
                nativeSetConf(native, "fea", f[2])
                nativeSetConf(native, "key", "${f[3]},${f[4]},${f[5]}")
                nativeSetConf(native, "keyon", if (f[0] == "none") "0" else "1")
                nativeSetConf(native, "prior", "1")
                Log.i(TAG, "prior for $folder: $prior")
            }
        } else {
            nativeSetConf(native, "prior", "0")
        }

        proj?.let { nativeSetConf(native, "proj", it) }
        stereo?.let { nativeSetConf(native, "stereo", it) }
        if (prior == null) {
            nativeSetConf(native, "keyon", if (looksAR) "1" else "0")
            nativeSetConf(native, "mode", "auto")
        }
        Log.i(TAG, "file config: proj=$proj stereo=$stereo looksAR=$looksAR")
    }

    /** the detector's verdict for the current file, for the player UI */
    @Suppress("unused")
    fun onDetected(mode: String, kr: Float, kg: Float, kb: Float, tol: Float,
                   fea: Float, settled: Boolean) {
        Log.i(TAG, "detected $mode key=$kr,$kg,$kb tol=$tol fea=$fea settled=$settled")
        // only a settled verdict is worth remembering: a provisional reading
        // from one early frame is exactly what this memory is meant to beat
        if (settled) playingUrl?.let { u ->
            val folder = u.substringBeforeLast('/', "")
            prefs().edit().putString("verdict:$folder",
                "%s,%.0f,%.0f,%.0f,%.0f,%.0f".format(mode, tol, fea, kr, kg, kb)).apply()
        }
        val p = panel ?: return
        runOnUiThread { p.showDetection(mode, kr, kg, kb, tol, fea, settled) }
    }

    fun quit() {
        stopPlayback()
        finishAndRemoveTask()
    }

    // ---- Panel.Host ------------------------------------------------------

    override fun play(url: String, name: String) {
        runOnUiThread {
            player?.release()
            player = null
            val surface = pendingSurface
            if (surface == null) { Log.e(TAG, "no video surface yet"); return@runOnUiThread }
            playingUrl = url
            configureForFile(url)
            startPlaybackOf(url, surface)
            ui.removeCallbacks(posTicker)
            ui.post(posTicker)
            if (native != 0L) nativeSetPlaying(native, true)
        }
    }

    override fun stopPlayback() {
        runOnUiThread {
            if (native != 0L) nativeSetPlaying(native, false)
            ui.removeCallbacks(posTicker)
            player?.release(); player = null
            panel?.onStopped()
        }
    }

    override fun togglePause(): Boolean {
        val p = player ?: return false
        p.playWhenReady = !p.playWhenReady
        return !p.playWhenReady
    }

    override fun seekBy(ms: Long) {
        val p = player ?: return
        p.seekTo((p.currentPosition + ms).coerceAtLeast(0))
    }

    override fun seekTo(ms: Long) {
        val p = player ?: return
        p.seekTo(ms.coerceAtLeast(0))
    }

    /* The detector samples by media position, so it has to keep hearing it
       even with the menu hidden - the player screen's clock is not running
       then, and detection would stall half way through a film. */
    private val posTicker = object : Runnable {
        override fun run() {
            val p = player
            if (p != null && native != 0L) {
                nativeSetPos(native, p.currentPosition.coerceAtLeast(0).toFloat())
                ui.postDelayed(this, 500)
            }
        }
    }

    private fun reportPos(ms: Long) { if (native != 0L) nativeSetPos(native, ms.toFloat()) }

    override fun position(): LongArray {
        val p = player ?: return longArrayOf(0, 0)
        reportPos(p.currentPosition.coerceAtLeast(0))
        return longArrayOf(p.currentPosition.coerceAtLeast(0),
                           if (p.duration > 0) p.duration else 0)
    }

    override fun setFloat(name: String, v: Float) {
        live[name] = v.toString()
        if (native != 0L) nativeSetFloat(native, name, v)
    }

    override fun setKeyOn(on: Boolean) = setFloat("keyon", if (on) 1f else 0f)

    override fun conf(key: String): String? = when (key) {
        "base" -> opt("base") ?: "https://192.168.1.60"
        "authHeader" -> authHeader()
        else -> live[key] ?: opt(key)
    }

    override fun prefs(): android.content.SharedPreferences =
        getSharedPreferences("vrkey", MODE_PRIVATE)

    private fun authHeader(): String? {
        val user = opt("user") ?: return null
        val pass = opt("pass") ?: ""
        return "Basic " + Base64.encodeToString("$user:$pass".toByteArray(), Base64.NO_WRAP)
    }

    /** Called every frame on the render thread, with the GL context current. */
    @Suppress("unused")
    fun updateTexture(matrix: FloatArray): Boolean {
        val st = surfaceTexture ?: return false
        return try {
            st.updateTexImage()
            st.getTransformMatrix(matrix)
            true
        } catch (e: Throwable) {
            Log.e(TAG, "updateTexImage: ${e.message}")
            false
        }
    }

    /** intent extra wins, then vrkey.conf, then the caller's default */
    private fun opt(key: String): String? =
        intent.getStringExtra(key) ?: defaults[key]

    private fun readConf(): Map<String, String> {
        val f = java.io.File(getExternalFilesDir(null), "vrkey.conf")
        if (!f.isFile) { Log.i(TAG, "no ${f.absolutePath}"); return emptyMap() }
        return try {
            f.readLines()
                .map { it.trim() }
                .filter { it.isNotEmpty() && !it.startsWith("#") && it.contains("=") }
                .associate { it.substringBefore("=").trim() to it.substringAfter("=").trim() }
                .also { Log.i(TAG, "vrkey.conf: ${it.keys}") }
        } catch (e: Throwable) { Log.w(TAG, "vrkey.conf: ${e.message}"); emptyMap() }
    }

    private fun startPlayback(surface: Surface) {
        val url = intent.getStringExtra("url")
        if (url.isNullOrBlank()) { Log.i(TAG, "idle: waiting for a pick in the menu"); return }
        startPlaybackOf(url, surface)
        if (native != 0L) nativeSetPlaying(native, true)
    }

    private fun startPlaybackOf(url: String, surface: Surface) {
        val headers = HashMap<String, String>()
        authHeader()?.let { headers["Authorization"] = it }

        val http = DefaultHttpDataSource.Factory()
            .setAllowCrossProtocolRedirects(true)
            .setConnectTimeoutMs(15000)
            .setReadTimeoutMs(15000)
            .setDefaultRequestProperties(headers)

        val p = ExoPlayer.Builder(this).build()
        p.setVideoSurface(surface)
        p.setMediaSource(ProgressiveMediaSource.Factory(http).createMediaSource(MediaItem.fromUri(url)))
        p.repeatMode = ExoPlayer.REPEAT_MODE_ONE
        p.playWhenReady = true
        p.prepare()
        p.addListener(object : androidx.media3.common.Player.Listener {
            override fun onPlayerError(error: androidx.media3.common.PlaybackException) {
                Log.e(TAG, "player error: ${error.errorCodeName} ${error.message}", error)
            }
            override fun onVideoSizeChanged(size: androidx.media3.common.VideoSize) {
                Log.i(TAG, "video ${size.width}x${size.height}")
            }
        })
        player = p
        Log.i(TAG, "playing $url")
    }

    /**
     * vrkey's nginx serves a self-signed certificate and sends only the leaf,
     * no CA, so PKIX has no anchor to build a path to. Rather than trust
     * everything, pin: the exact certificate ships in the APK's assets and the
     * connection is accepted only when the server presents that same
     * certificate, byte for byte. A different host on the LAN still fails.
     */
    private fun trustSelfSignedServer() {
        try {
            val pinned: List<X509Certificate> = assets.open("vrkey-server.pem").use { input ->
                CertificateFactory.getInstance("X.509")
                    .generateCertificates(input)
                    .map { it as X509Certificate }
            }
            if (pinned.isEmpty()) { Log.w(TAG, "no pinned cert in assets"); return }
            val fingerprints = pinned.map { it.encoded.toList() }.toSet()

            fun matches(chain: Array<out java.security.cert.Certificate>?): Boolean =
                chain?.firstOrNull()?.encoded?.toList() in fingerprints

            val tm = object : X509TrustManager {
                override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) =
                    throw java.security.cert.CertificateException("client certs not used")
                override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) {
                    if (!matches(chain))
                        throw java.security.cert.CertificateException("server certificate is not the pinned vrkey cert")
                }
                override fun getAcceptedIssuers(): Array<X509Certificate> = pinned.toTypedArray()
            }

            val ctx = SSLContext.getInstance("TLS")
            ctx.init(null, arrayOf<javax.net.ssl.TrustManager>(tm), null)
            HttpsURLConnection.setDefaultSSLSocketFactory(ctx.socketFactory)
            // the cert has no SAN for a bare LAN IP, so identity comes from the pin
            HttpsURLConnection.setDefaultHostnameVerifier { _, session ->
                try { matches(session.peerCertificates) }
                catch (e: Exception) { Log.e(TAG, "pin check: ${e.message}"); false }
            }
            Log.i(TAG, "pinned ${pinned.size} cert(s), leaf ${pinned[0].subjectDN}")
        } catch (e: Throwable) {
            Log.w(TAG, "no pinned cert (${e.message}); https to vrkey will fail")
        }
    }

    /** singleTask means a relaunch arrives here; the run helper force-stops
     *  first, so just note it rather than half-reconfiguring a live session. */
    override fun onNewIntent(newIntent: android.content.Intent?) {
        super.onNewIntent(newIntent)
        Log.i(TAG, "new intent ignored - force-stop and relaunch to change settings")
    }

    override fun onDestroy() {
        player?.release(); player = null
        pendingSurface?.release()
        surfaceTexture?.release()
        tapReceiver?.let { runCatching { unregisterReceiver(it) } }
        if (native != 0L) { nativeDestroy(native); native = 0 }
        super.onDestroy()
    }
}

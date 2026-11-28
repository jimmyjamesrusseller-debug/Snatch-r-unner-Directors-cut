package io.github.snatchrunner

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Typeface
import android.net.Uri
import android.os.Bundle
import android.view.WindowManager
import android.widget.ScrollView
import android.widget.TextView
import kotlin.concurrent.thread

/** Runs the game at 60 frames per second and shows it with touch controls. */
class GameActivity : Activity() {

    private lateinit var view: GameView
    @Volatile private var session: DiscFolder.Session? = null
    private var worker: Thread? = null
    @Volatile private var running = false
    @Volatile private var paused = false
    @Volatile private var menuOpen = false
    private val core = Any()  // guards native calls on the game, from the emulation and UI threads

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        view = GameView(this)
        setContentView(view)
        val tree = intent.getStringExtra(EXTRA_TREE)?.let(Uri::parse) ?: return finish()
        running = true
        worker = thread(name = "emulation") { run(tree) }
    }

    private fun run(tree: Uri) {
        val s = try {
            DiscFolder(contentResolver, tree).start()
        } catch (e: Exception) {
            runOnUiThread { showText("Could not start the game", e.message ?: e.toString()) }
            return
        }
        session = s
        val pixels = IntArray(GameView.SCREEN_W * GameView.SCREEN_H)
        var next = System.nanoTime()
        while (running) {
            if (paused || menuOpen) {
                Thread.sleep(50)
                next = System.nanoTime()
                continue
            }
            val width = synchronized(core) { NativeCore.runFrame(s.handle, view.pad, pixels) }
            view.present(pixels, width)
            if (width == 0) {
                val report = synchronized(core) { NativeCore.gameReport(s.handle) }
                runOnUiThread { showText("The game stopped", report) }
                break
            }
            next += FRAME_NS
            val wait = next - System.nanoTime()
            if (wait > 0) Thread.sleep(wait / 1_000_000, (wait % 1_000_000).toInt())
            else if (wait < -4 * FRAME_NS) next = System.nanoTime()  // fell behind: don't race to catch up
        }
    }

    /** Back pauses the game and shows what the machine is doing, with the choice to go on or quit. */
    @Deprecated("Still delivered for this app's target SDK; kept for Android 8-12.")
    override fun onBackPressed() {
        val s = session ?: return finish()
        if (menuOpen) return
        menuOpen = true
        val report = synchronized(core) { NativeCore.gameReport(s.handle) }
        AlertDialog.Builder(this)
            .setTitle(R.string.paused)
            .setView(reportView(report))
            .setPositiveButton(R.string.resume) { _, _ -> menuOpen = false }
            .setNegativeButton(R.string.quit) { _, _ -> finish() }
            .setOnCancelListener { menuOpen = false }
            .show()
    }

    private fun showText(title: String, body: String) {
        if (isFinishing) return
        AlertDialog.Builder(this)
            .setTitle(title)
            .setView(reportView(body))
            .setPositiveButton(android.R.string.ok) { _, _ -> finish() }
            .setOnCancelListener { finish() }
            .show()
    }

    private fun reportView(body: String): ScrollView {
        val tv = TextView(this).apply {
            typeface = Typeface.MONOSPACE
            textSize = 11f
            setTextIsSelectable(true)
            text = body
            val pad = (12 * resources.displayMetrics.density).toInt()
            setPadding(pad, pad, pad, pad)
        }
        return ScrollView(this).apply { addView(tv) }
    }

    override fun onPause() {
        super.onPause()
        paused = true
    }

    override fun onResume() {
        super.onResume()
        paused = false
    }

    override fun onDestroy() {
        running = false
        worker?.join(2000)
        session?.close()
        session = null
        super.onDestroy()
    }

    companion object {
        const val EXTRA_TREE = "tree"
        private const val FRAME_NS = 16_683_333L  // 59.94 frames per second (NTSC)
    }
}

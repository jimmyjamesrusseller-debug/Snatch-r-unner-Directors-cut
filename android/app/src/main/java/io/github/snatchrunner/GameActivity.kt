package io.github.snatchrunner

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Typeface
import android.net.Uri
import android.os.Bundle
import android.view.WindowManager
import android.widget.ScrollView
import android.widget.TextView
import java.io.File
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
        view.gunEnabled = getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(PREF_GUN, true)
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
        loadSaves(s.handle)
        val pixels = IntArray(GameView.SCREEN_W * GameView.SCREEN_H)
        var next = System.nanoTime()
        var frame = 0L
        while (running) {
            if (paused || menuOpen) {
                storeSaves(s.handle)
                Thread.sleep(50)
                next = System.nanoTime()
                continue
            }
            val gun = view.gunFrame()
            val width = synchronized(core) {
                val pad = view.pad
                NativeCore.setGun(s.handle, gun.connected, gun.x, gun.y, gun.onScreen, gun.trigger,
                                  pad and GameView.GUN_START != 0)
                val w = NativeCore.runFrame(s.handle, (pad and 0xFF) or gun.tapPad, pixels)
                view.gunInUse = NativeCore.gunInUse(s.handle)
                w
            }
            if (++frame % 30 == 0L) storeSaves(s.handle)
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
        storeSaves(s.handle)
    }

    // Saved games: the console's internal backup RAM, one file for all games, in app storage.
    private val saveFile get() = File(filesDir, "backup-ram.snrbram")

    private fun loadSaves(handle: Long) {
        val f = saveFile
        if (!f.exists()) return
        val ok = try {
            synchronized(core) { NativeCore.loadBackupRam(handle, f.readBytes()) }
        } catch (e: Exception) {
            false
        }
        if (!ok) {
            // Keep the unreadable file rather than overwrite it with an empty backup RAM.
            f.renameTo(File(filesDir, "backup-ram.unreadable-${System.currentTimeMillis()}"))
            runOnUiThread { android.widget.Toast.makeText(this, R.string.saves_unreadable, android.widget.Toast.LENGTH_LONG).show() }
        }
    }

    private fun storeSaves(handle: Long) {
        val data = synchronized(core) { NativeCore.takeBackupRam(handle) } ?: return
        try {
            val tmp = File(filesDir, "backup-ram.tmp")
            tmp.outputStream().use { out ->
                out.write(data)
                out.fd.sync()
            }
            if (!tmp.renameTo(saveFile)) throw java.io.IOException("rename failed")
        } catch (e: Exception) {
            runOnUiThread { android.widget.Toast.makeText(this, getString(R.string.saves_failed, e.message), android.widget.Toast.LENGTH_LONG).show() }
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
            .setNeutralButton(if (view.gunEnabled) R.string.gun_off else R.string.gun_on) { _, _ ->
                view.gunEnabled = !view.gunEnabled
                getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(PREF_GUN, view.gunEnabled).apply()
                menuOpen = false
            }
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
        private const val PREFS = "settings"
        private const val PREF_GUN = "lightGun"
        private const val FRAME_NS = 16_683_333L  // 59.94 frames per second (NTSC)
    }
}

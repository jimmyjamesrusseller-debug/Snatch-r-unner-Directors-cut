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
        autosaves().firstOrNull()?.let { nextAuto = if (it.name.startsWith(AUTO_A)) AUTO_B else AUTO_A }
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
                view.takeMenuTap()?.let { NativeCore.menuTap(s.handle, it[0], it[1]) }
                val w = NativeCore.runFrame(s.handle, pad and 0xFF, pixels)
                view.gunInUse = NativeCore.gunInUse(s.handle)
                w
            }
            if (++frame % 30 == 0L) storeSaves(s.handle)
            if (frame % AUTOSAVE_FRAMES == 0L) autosave(s.handle)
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
        var dialog: AlertDialog? = null
        val actions = listOf(
            getString(R.string.save_state) to { saveStateNow(s.handle) },
            getString(R.string.load_state) to { loadStateFile(s.handle, stateFile(QUICK)) },
            getString(R.string.load_autosave, age(autosaves().getOrNull(0))) to {
                loadStateFile(s.handle, autosaves().getOrNull(0))
            },
            getString(R.string.load_older_autosave, age(autosaves().getOrNull(1))) to {
                loadStateFile(s.handle, autosaves().getOrNull(1))
            },
        )
        val menu = android.widget.LinearLayout(this).apply {
            orientation = android.widget.LinearLayout.VERTICAL
            for ((label, action) in actions) addView(android.widget.Button(this@GameActivity).apply {
                text = label
                isAllCaps = false
                setOnClickListener {
                    action()
                    dialog?.dismiss()
                    menuOpen = false
                }
            })
            addView(reportView(report))
        }
        dialog = AlertDialog.Builder(this)
            .setTitle(R.string.paused)
            .setView(menu)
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

    // Save states: one quick slot plus two autosaves (every 2 minutes of play, oldest replaced).
    // They are full machine snapshots in app storage, for this disc and this app's state format.
    private fun stateFile(name: String) = File(filesDir, "$name.snrstate")
    private fun autosaves(): List<File> =
        listOf(stateFile(AUTO_A), stateFile(AUTO_B)).filter { it.exists() }.sortedByDescending { it.lastModified() }

    private fun age(f: File?): String {
        if (f == null) return getString(R.string.none)
        val min = (System.currentTimeMillis() - f.lastModified()) / 60_000
        return if (min < 1) getString(R.string.just_now) else getString(R.string.minutes_ago, min)
    }

    private fun writeAtomically(f: File, data: ByteArray) {
        val tmp = File(f.path + ".tmp")
        tmp.outputStream().use { out ->
            out.write(data)
            out.fd.sync()
        }
        if (!tmp.renameTo(f)) throw java.io.IOException("rename failed")
    }

    private fun saveStateNow(handle: Long) {
        val data = synchronized(core) { NativeCore.saveState(handle) }
        val ok = try { writeAtomically(stateFile(QUICK), data); true } catch (e: Exception) { false }
        toast(if (ok) getString(R.string.state_saved) else getString(R.string.state_save_failed))
    }

    private fun loadStateFile(handle: Long, f: File?) {
        if (f == null || !f.exists()) return toast(getString(R.string.no_state))
        val ok = try {
            val data = f.readBytes()
            synchronized(core) { NativeCore.loadState(handle, data) }
        } catch (e: Exception) {
            false
        }
        toast(if (ok) getString(R.string.state_loaded) else getString(R.string.state_load_failed))
    }

    // Called on the emulation thread every AUTOSAVE_FRAMES; the file is written on another thread.
    private val autosaveWriter = java.util.concurrent.Executors.newSingleThreadExecutor()
    private var nextAuto = AUTO_A
    private fun autosave(handle: Long) {
        val data = synchronized(core) { NativeCore.saveState(handle) }
        val f = stateFile(nextAuto)
        nextAuto = if (nextAuto == AUTO_A) AUTO_B else AUTO_A
        autosaveWriter.execute {
            try { writeAtomically(f, data) } catch (e: Exception) { /* keep playing; the other slot remains */ }
        }
    }

    private fun toast(msg: String) = runOnUiThread {
        android.widget.Toast.makeText(this, msg, android.widget.Toast.LENGTH_SHORT).show()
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
        private const val QUICK = "state-quick"
        private const val AUTO_A = "state-auto-1"
        private const val AUTO_B = "state-auto-2"
        private const val AUTOSAVE_FRAMES = 60L * 60 * 2  // 2 minutes of play
        private const val FRAME_NS = 16_683_333L  // 59.94 frames per second (NTSC)
    }
}

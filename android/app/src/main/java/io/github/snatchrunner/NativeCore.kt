package io.github.snatchrunner

object NativeCore {
    init {
        System.loadLibrary("snrjni")
    }

    /** Returns a text report of the disc: tracks, system area, file list. */
    @JvmStatic
    external fun inspectDisc(cueText: String, names: Array<String>, fds: IntArray): String

    /** Same report for a .chd image passed as an open descriptor. */
    @JvmStatic
    external fun inspectChd(fd: Int): String

    /** Starts the game from a cue sheet. Returns a handle, or 0 (see [lastError]).
     *  The descriptors must stay open until [closeGame]. */
    @JvmStatic
    external fun openGame(cueText: String, names: Array<String>, fds: IntArray): Long

    /** Starts the game from a .chd image. Returns a handle, or 0. */
    @JvmStatic
    external fun openGameChd(fd: Int): Long

    @JvmStatic
    external fun lastError(): String

    /** Runs one video frame with the pad buttons held ([Pad] bits) and copies the 320x224 picture
     *  into pixels. Returns the picture's width (320 or 256), or 0 once the game has stopped. */
    @JvmStatic
    external fun runFrame(handle: Long, pad: Int, pixels: IntArray): Int

    /** A tap on picture pixel (x, y) outside shooting scenes: moves a menu's highlight bar to
     *  that row and picks it, or presses A when there is no menu. */
    @JvmStatic
    external fun menuTap(handle: Long, x: Int, y: Int)

    /** Light gun (Konami Justifier) in port 2. x, y: aimed picture pixel (x within the width
     *  [runFrame] returns). onScreen false = aimed off the screen, so a shot reloads. */
    @JvmStatic
    external fun setGun(handle: Long, connected: Boolean, x: Int, y: Int, onScreen: Boolean, trigger: Boolean,
                        start: Boolean)

    /** A snapshot of the whole machine (save state). */
    @JvmStatic
    external fun saveState(handle: Long): ByteArray

    /** Restores a snapshot from [saveState]. False (nothing changed) if it does not fit. */
    @JvmStatic
    external fun loadState(handle: Long, data: ByteArray): Boolean

    /** True while the game is using the light gun (shooting scenes). */
    @JvmStatic
    external fun gunInUse(handle: Long): Boolean

    /** Puts saved games (from [takeBackupRam]) back before the first frame. False if not valid. */
    @JvmStatic
    external fun loadBackupRam(handle: Long, data: ByteArray): Boolean

    /** The saved games to store, or null if unchanged since the last call. */
    @JvmStatic
    external fun takeBackupRam(handle: Long): ByteArray?

    /** The same report as the disc screen's boot run, for the game so far. */
    @JvmStatic
    external fun gameReport(handle: Long): String

    @JvmStatic
    external fun closeGame(handle: Long)
}

/** Pad bits, matching SegaCd::kPad* in the core. */
object Pad {
    const val UP = 0x01
    const val DOWN = 0x02
    const val LEFT = 0x04
    const val RIGHT = 0x08
    const val B = 0x10
    const val C = 0x20
    const val A = 0x40
    const val START = 0x80
}

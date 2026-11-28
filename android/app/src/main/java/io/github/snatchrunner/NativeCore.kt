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
}

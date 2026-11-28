package io.github.snatchrunner

import android.content.ContentResolver
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract

/** A folder the user picked through the Storage Access Framework. */
class DiscFolder(private val resolver: ContentResolver, private val tree: Uri) {

    data class Entry(val name: String, val uri: Uri)

    fun list(): List<Entry> {
        val children = DocumentsContract.buildChildDocumentsUriUsingTree(
            tree, DocumentsContract.getTreeDocumentId(tree)
        )
        val out = mutableListOf<Entry>()
        resolver.query(
            children,
            arrayOf(
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
            ),
            null, null, null
        )?.use { c ->
            while (c.moveToNext()) {
                if (c.getString(2) == DocumentsContract.Document.MIME_TYPE_DIR) continue
                out += Entry(c.getString(1), DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)))
            }
        }
        return out.sortedBy { it.name.lowercase() }
    }

    private fun inspectChd(entries: List<Entry>): String {
        val chd = entries.firstOrNull { it.name.endsWith(".chd", ignoreCase = true) }
            ?: return "No .cue or .chd file in this folder. Pick the folder that holds your disc image.\n"
        val pfd = resolver.openFileDescriptor(chd.uri, "r") ?: return "Could not open ${chd.name}.\n"
        return pfd.use { "Disc: ${chd.name}\n\n" + NativeCore.inspectChd(it.fd) }
    }

    /** Opens the folder's first .cue sheet and every image file next to it, then inspects the disc.
     *  Native code reads through the open descriptors with pread; they stay open until it returns. */
    fun inspect(): String {
        val entries = list()
        val cue = entries.firstOrNull { it.name.endsWith(".cue", ignoreCase = true) }
            ?: return inspectChd(entries)
        val cueText = resolver.openInputStream(cue.uri)?.use { it.readBytes().toString(Charsets.UTF_8) }
            ?: return "Could not read ${cue.name}.\n"

        val imageExt = listOf(".bin", ".img", ".iso")
        val images = entries.filter { e -> imageExt.any { e.name.endsWith(it, ignoreCase = true) } }
        val opened = mutableListOf<ParcelFileDescriptor>()
        try {
            val names = mutableListOf<String>()
            val fds = mutableListOf<Int>()
            for (img in images) {
                val pfd = resolver.openFileDescriptor(img.uri, "r") ?: continue
                opened += pfd
                names += img.name
                fds += pfd.fd
            }
            return "Disc: ${cue.name}\n\n" + NativeCore.inspectDisc(cueText, names.toTypedArray(), fds.toIntArray())
        } finally {
            opened.forEach { it.close() }
        }
    }
}

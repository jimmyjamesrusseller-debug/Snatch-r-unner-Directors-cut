package io.github.snatchrunner

import android.app.Activity
import android.content.Intent
import android.graphics.Typeface
import android.net.Uri
import android.os.Bundle
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.Button
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.concurrent.thread

class MainActivity : Activity() {

    private lateinit var output: TextView
    private val prefs by lazy { getSharedPreferences("disc", MODE_PRIVATE) }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pad = (16 * resources.displayMetrics.density).toInt()

        val pick = Button(this).apply {
            text = getString(R.string.pick_folder)
            setOnClickListener { pickFolder() }
        }
        val play = Button(this).apply {
            text = getString(R.string.play)
            setOnClickListener {
                savedTree()?.let { tree ->
                    startActivity(Intent(this@MainActivity, GameActivity::class.java)
                        .putExtra(GameActivity.EXTRA_TREE, tree.toString()))
                }
            }
        }
        val rescan = Button(this).apply {
            text = getString(R.string.rescan)
            setOnClickListener { savedTree()?.let { scan(it) } }
        }
        output = TextView(this).apply {
            typeface = Typeface.MONOSPACE
            textSize = 12f
            setTextIsSelectable(true)
            text = getString(R.string.intro)
        }
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, pad, pad, pad)
            fitsSystemWindows = true
            addView(play, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(pick, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(rescan, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(
                ScrollView(this@MainActivity).apply {
                    addView(HorizontalScrollView(this@MainActivity).apply { addView(output) })
                },
                LinearLayout.LayoutParams(MATCH_PARENT, 0, 1f)
            )
        }
        setContentView(root)
        rescan.isEnabled = savedTree() != null
        play.isEnabled = savedTree() != null
    }

    private fun pickFolder() {
        startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_TREE)
    }

    @Deprecated("Framework Activity API; this app avoids AndroidX on purpose.")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val uri = data?.data
        if (requestCode != REQ_TREE || resultCode != RESULT_OK || uri == null) return
        contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
        prefs.edit().putString(KEY_TREE, uri.toString()).apply()
        recreate()
        scan(uri)
    }

    private fun savedTree(): Uri? {
        val s = prefs.getString(KEY_TREE, null) ?: return null
        val uri = Uri.parse(s)
        val granted = contentResolver.persistedUriPermissions.any { it.uri == uri && it.isReadPermission }
        return if (granted) uri else null
    }

    private fun scan(tree: Uri) {
        output.text = getString(R.string.reading)
        thread {
            val report = try {
                DiscFolder(contentResolver, tree).inspect()
            } catch (e: Exception) {
                "Error: ${e.message}\n"
            }
            runOnUiThread { output.text = report }
        }
    }

    companion object {
        private const val REQ_TREE = 1
        private const val KEY_TREE = "tree"
    }
}

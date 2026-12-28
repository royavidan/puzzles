package com.sgtpuzzles.app

import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.widget.Button
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.dialog.MaterialAlertDialogBuilder

class PuzzleActivity : AppCompatActivity(), PuzzleHost {

    private lateinit var bridge: NativeBridge
    private lateinit var puzzleView: PuzzleView
    private lateinit var statusBar: TextView
    private lateinit var keyBarScroll: HorizontalScrollView
    private lateinit var keyBar: LinearLayout

    private var gameIndex: Int = 0
    private var gameName: String = ""
    private var canUndo = false
    private var canRedo = false
    private var canSolve = false
    private var lastStatus = 0
    private var surfaceW = 0
    private var surfaceH = 0

    private val timerHandler = Handler(Looper.getMainLooper())
    private var timerRunning = false
    private var lastTickMs = 0L

    private val timerRunnable = object : Runnable {
        override fun run() {
            if (!timerRunning) return
            val now = SystemClock.uptimeMillis()
            val dt = ((now - lastTickMs).coerceAtLeast(1L)) / 1000f
            lastTickMs = now
            bridge.timerTick(dt)
            if (timerRunning) {
                timerHandler.postDelayed(this, 16L)
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        ThemeManager.applySavedTheme(this)
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_puzzle)

        gameIndex = intent.getIntExtra(EXTRA_GAME_INDEX, 0)
        gameName = intent.getStringExtra(EXTRA_GAME_NAME) ?: getString(R.string.app_name)

        val toolbar = findViewById<MaterialToolbar>(R.id.toolbar)
        setSupportActionBar(toolbar)
        supportActionBar?.setDisplayHomeAsUpEnabled(true)
        supportActionBar?.title = gameName

        puzzleView = findViewById(R.id.puzzleView)
        statusBar = findViewById(R.id.statusBar)
        keyBarScroll = findViewById(R.id.keyBarScroll)
        keyBar = findViewById(R.id.keyBar)

        val prefsDir = filesDir.absolutePath
        bridge = NativeBridge(this, prefsDir)
        bridge.loadGame(gameIndex, ThemeManager.isDarkTheme(this))

        val savedState = savedInstanceState?.getString(KEY_SAVED_STATE)
            ?: getSharedPreferences(STATE_PREFS, MODE_PRIVATE).getString(gameName, null)
        if (!savedState.isNullOrEmpty()) {
            bridge.deserialise(savedState)
        }

        val caps = bridge.getCapabilities()
        if (caps.size >= 6) {
            canUndo = caps[0] != 0
            canRedo = caps[1] != 0
            canSolve = caps[2] != 0
            statusBar.visibility = if (caps[4] != 0) View.VISIBLE else View.GONE
            lastStatus = caps[5]
        }

        puzzleView.onPointerEvent = { x, y, button ->
            bridge.sendKey(x, y, button)
        }
        puzzleView.onSurfaceSizeChanged = { w, h ->
            surfaceW = w
            surfaceH = h
            resizeAndRedraw()
        }

        rebuildKeyBar()
    }

    private fun resizeAndRedraw() {
        if (surfaceW <= 0 || surfaceH <= 0) return
        val dpr = resources.displayMetrics.density.toDouble()
        val dims = bridge.resize(surfaceW, surfaceH, dpr)
        if (dims.size == 2 && dims[0] > 0 && dims[1] > 0) {
            puzzleView.ensureBackingStore(dims[0], dims[1])
            bridge.redraw(true)
        }
    }

    private fun rebuildKeyBar() {
        val keys = bridge.requestKeys()
        keyBar.removeAllViews()
        if (keys.isEmpty()) {
            keyBarScroll.visibility = View.GONE
            return
        }
        keyBarScroll.visibility = View.VISIBLE
        for (k in keys) {
            val btn = Button(this).apply {
                text = k.label
                minWidth = 0
                minimumWidth = 0
                setOnClickListener { bridge.sendKey(0, 0, k.button) }
            }
            keyBar.addView(btn)
        }
        val swapBtn = Button(this).apply {
            text = if (puzzleView.secondaryClickMode) "R-Click" else "L-Click"
            setOnClickListener {
                puzzleView.secondaryClickMode = !puzzleView.secondaryClickMode
                text = if (puzzleView.secondaryClickMode) "R-Click" else "L-Click"
            }
        }
        keyBar.addView(swapBtn)
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        bridge.serialise()?.let { outState.putString(KEY_SAVED_STATE, it) }
    }

    override fun onPause() {
        super.onPause()
        setTimerActive(false)
        bridge.serialise()?.let { state ->
            getSharedPreferences(STATE_PREFS, MODE_PRIVATE)
                .edit()
                .putString(gameName, state)
                .apply()
        }
    }

    override fun onDestroy() {
        setTimerActive(false)
        puzzleView.releaseResources()
        bridge.destroy()
        super.onDestroy()
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        menuInflater.inflate(R.menu.menu_puzzle, menu)
        return true
    }

    override fun onPrepareOptionsMenu(menu: Menu): Boolean {
        menu.findItem(R.id.action_undo)?.isEnabled = canUndo
        menu.findItem(R.id.action_redo)?.isEnabled = canRedo
        menu.findItem(R.id.action_solve)?.isVisible = canSolve
        menu.findItem(R.id.action_dark_theme)?.isChecked = ThemeManager.isDarkTheme(this)
        return super.onPrepareOptionsMenu(menu)
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        return when (item.itemId) {
            android.R.id.home -> {
                finish()
                true
            }
            R.id.action_undo -> {
                bridge.undo()
                true
            }
            R.id.action_redo -> {
                bridge.redo()
                true
            }
            R.id.action_new -> {
                bridge.newGame()
                true
            }
            R.id.action_restart -> {
                bridge.restartGame()
                true
            }
            R.id.action_type -> {
                showTypeDialog()
                true
            }
            R.id.action_solve -> {
                val err = bridge.solve()
                if (err != null) {
                    Toast.makeText(this, err, Toast.LENGTH_SHORT).show()
                }
                true
            }
            R.id.action_specific -> {
                ConfigDialogHelper.show(this, bridge, NativeBridge.CFG_DESC) {
                    resizeAndRedraw()
                    rebuildKeyBar()
                }
                true
            }
            R.id.action_seed -> {
                ConfigDialogHelper.show(this, bridge, NativeBridge.CFG_SEED) {
                    resizeAndRedraw()
                    rebuildKeyBar()
                }
                true
            }
            R.id.action_prefs -> {
                ConfigDialogHelper.show(this, bridge, NativeBridge.CFG_PREFS) {
                    bridge.redraw(true)
                }
                true
            }
            R.id.action_dark_theme -> {
                val next = !ThemeManager.isDarkTheme(this)
                ThemeManager.setDarkTheme(this, next)
                item.isChecked = next
                bridge.setDarkMode(next)
                true
            }
            else -> super.onOptionsItemSelected(item)
        }
    }

    private fun showTypeDialog() {
        val presets = bridge.getPresets()
        val currentId = bridge.getCurrentPreset()
        val recent = RecentTypesStore.load(this, gameName)

        val labels = mutableListOf<String>()
        val actions = mutableListOf<() -> Unit>()

        // 1. Standard presets (with indentation for submenus)
        for (entry in presets) {
            val indent = "  ".repeat(entry.depth)
            when (entry.kind) {
                'P' -> {
                    val mark = if (entry.id == currentId) "\u2713 " else "   "
                    labels.add("$indent$mark${entry.title}")
                    actions.add {
                        bridge.selectPreset(entry.id)
                        resizeAndRedraw()
                        rebuildKeyBar()
                    }
                }
                'S' -> {
                    labels.add("$indent\u25B8 ${entry.title}")
                    actions.add {}
                }
                'C' -> {
                    // Insert "Recent" submenu right before "Custom..."
                    labels.add("   ${getString(R.string.recent_types)} \u25B8")
                    actions.add { showRecentDialog(recent) }

                    val mark = if (currentId < 0) "\u2713 " else "   "
                    labels.add("$mark${getString(R.string.custom_type)}")
                    actions.add {
                        ConfigDialogHelper.show(this, bridge, NativeBridge.CFG_SETTINGS) {
                            resizeAndRedraw()
                            rebuildKeyBar()
                        }
                    }
                }
            }
        }

        // If the game has presets but no Custom option, still expose Recent at the bottom
        if (presets.none { it.kind == 'C' } && presets.isNotEmpty()) {
            labels.add("   ${getString(R.string.recent_types)} \u25B8")
            actions.add { showRecentDialog(recent) }
        }

        MaterialAlertDialogBuilder(this)
            .setTitle(R.string.menu_type)
            .setItems(labels.toTypedArray()) { _, which ->
                actions.getOrNull(which)?.invoke()
            }
            .show()
    }

    private fun showRecentDialog(recent: List<RecentType>) {
        if (recent.isEmpty()) {
            MaterialAlertDialogBuilder(this)
                .setTitle(R.string.recent_types)
                .setMessage(R.string.no_recent_types)
                .setPositiveButton(android.R.string.ok, null)
                .show()
            return
        }
        val labels = recent.map { it.label }.toTypedArray()
        MaterialAlertDialogBuilder(this)
            .setTitle(R.string.recent_types)
            .setItems(labels) { _, which ->
                val chosen = recent[which]
                if (bridge.selectParams(chosen.params)) {
                    resizeAndRedraw()
                    rebuildKeyBar()
                }
            }
            .show()
    }

    // PuzzleHost callbacks (invoked on UI thread from JNI)
    override fun drawRect(x: Int, y: Int, w: Int, h: Int, colour: Int) =
        puzzleView.drawRect(x, y, w, h, colour)

    override fun drawLine(x1: Int, y1: Int, x2: Int, y2: Int, colour: Int) =
        puzzleView.drawLine(x1, y1, x2, y2, colour)

    override fun drawThickLine(thickness: Float, x1: Float, y1: Float, x2: Float, y2: Float, colour: Int) =
        puzzleView.drawThickLine(thickness, x1, y1, x2, y2, colour)

    override fun drawPoly(coords: IntArray, fillColour: Int, outlineColour: Int) =
        puzzleView.drawPoly(coords, fillColour, outlineColour)

    override fun drawCircle(cx: Int, cy: Int, radius: Int, fillColour: Int, outlineColour: Int) =
        puzzleView.drawCircle(cx, cy, radius, fillColour, outlineColour)

    override fun drawText(x: Int, y: Int, fontType: Int, fontSize: Int, align: Int, colour: Int, text: String) =
        puzzleView.drawText(x, y, fontType, fontSize, align, colour, text)

    override fun clip(x: Int, y: Int, w: Int, h: Int) = puzzleView.clip(x, y, w, h)

    override fun unclip() = puzzleView.unclip()

    override fun startDraw() = puzzleView.startDraw()

    override fun endDraw() = puzzleView.endDraw()

    override fun drawUpdate(x: Int, y: Int, w: Int, h: Int) = puzzleView.drawUpdate(x, y, w, h)

    override fun blitterNew(id: Int, w: Int, h: Int) = puzzleView.blitterNew(id, w, h)

    override fun blitterFree(id: Int) = puzzleView.blitterFree(id)

    override fun blitterSave(id: Int, x: Int, y: Int) = puzzleView.blitterSave(id, x, y)

    override fun blitterLoad(id: Int, x: Int, y: Int) = puzzleView.blitterLoad(id, x, y)

    override fun setStatusBar(text: String) {
        statusBar.text = text
    }

    override fun setPalette(argb: IntArray) {
        puzzleView.setPalette(argb)
    }

    override fun setTimerActive(active: Boolean) {
        if (active == timerRunning) return
        timerRunning = active
        timerHandler.removeCallbacks(timerRunnable)
        if (active) {
            lastTickMs = SystemClock.uptimeMillis()
            timerHandler.postDelayed(timerRunnable, 16L)
        }
    }

    override fun onRecentType(gameName: String, encoded: String, label: String) {
        RecentTypesStore.record(this, gameName, encoded, label)
    }

    override fun onStateChanged(canUndo: Boolean, canRedo: Boolean, status: Int) {
        this.canUndo = canUndo
        this.canRedo = canRedo
        if (status > 0 && lastStatus <= 0) {
            Toast.makeText(this, R.string.puzzle_solved, Toast.LENGTH_SHORT).show()
        }
        lastStatus = status
        invalidateOptionsMenu()
    }

    companion object {
        const val EXTRA_GAME_INDEX = "game_index"
        const val EXTRA_GAME_NAME = "game_name"
        private const val KEY_SAVED_STATE = "saved_state"
        private const val STATE_PREFS = "puzzles_saved_states"
    }
}

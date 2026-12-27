package com.sgtpuzzles.app

data class GameInfo(
    val index: Int,
    val name: String,
    val canSolve: Boolean,
    val canConfigure: Boolean,
    val wantsStatusbar: Boolean
)

data class PresetEntry(
    val kind: Char, // 'P' = preset, 'S' = submenu header, 'C' = custom
    val id: Int,
    val depth: Int,
    val title: String
)

data class KeyButton(
    val button: Int,
    val label: String
)

interface PuzzleHost {
    fun drawRect(x: Int, y: Int, w: Int, h: Int, colour: Int)
    fun drawLine(x1: Int, y1: Int, x2: Int, y2: Int, colour: Int)
    fun drawThickLine(thickness: Float, x1: Float, y1: Float, x2: Float, y2: Float, colour: Int)
    fun drawPoly(coords: IntArray, fillColour: Int, outlineColour: Int)
    fun drawCircle(cx: Int, cy: Int, radius: Int, fillColour: Int, outlineColour: Int)
    fun drawText(x: Int, y: Int, fontType: Int, fontSize: Int, align: Int, colour: Int, text: String)
    fun clip(x: Int, y: Int, w: Int, h: Int)
    fun unclip()
    fun startDraw()
    fun endDraw()
    fun drawUpdate(x: Int, y: Int, w: Int, h: Int)
    fun blitterNew(id: Int, w: Int, h: Int)
    fun blitterFree(id: Int)
    fun blitterSave(id: Int, x: Int, y: Int)
    fun blitterLoad(id: Int, x: Int, y: Int)
    fun setStatusBar(text: String)
    fun setPalette(argb: IntArray)
    fun setTimerActive(active: Boolean)
    fun onRecentType(gameName: String, encoded: String, label: String)
    fun onStateChanged(canUndo: Boolean, canRedo: Boolean, status: Int)
}

class NativeBridge(
    private val host: PuzzleHost,
    prefsDir: String
) {
    private var handle: Long = nativeCreate(this, prefsDir)

    fun destroy() {
        if (handle != 0L) {
            nativeDestroy(handle)
            handle = 0L
        }
    }

    fun loadGame(gameIndex: Int, darkMode: Boolean): Boolean =
        nativeLoadGame(handle, gameIndex, darkMode)

    fun resize(widthPx: Int, heightPx: Int, dpr: Double): IntArray =
        nativeResize(handle, widthPx, heightPx, dpr)

    fun redraw(force: Boolean = false) = nativeRedraw(handle, force)

    fun sendKey(x: Int, y: Int, key: Int): Int = nativeSendKey(handle, x, y, key)

    fun timerTick(dtSeconds: Float) = nativeTimerTick(handle, dtSeconds)

    fun newGame() = nativeNewGame(handle)

    fun restartGame() = nativeRestartGame(handle)

    fun undo() = nativeUndo(handle)

    fun redo() = nativeRedo(handle)

    fun solve(): String? = nativeSolve(handle)

    fun setDarkMode(dark: Boolean) = nativeSetDarkMode(handle, dark)

    fun getPresets(): List<PresetEntry> {
        val raw = nativeGetPresets(handle)
        return raw.mapNotNull { line ->
            val parts = line.split('\t')
            when (parts.firstOrNull()) {
                "P" -> if (parts.size >= 4) {
                    PresetEntry('P', parts[1].toIntOrNull() ?: -1, parts[2].toIntOrNull() ?: 0, parts[3])
                } else null
                "S" -> if (parts.size >= 3) {
                    PresetEntry('S', -1, parts[1].toIntOrNull() ?: 0, parts[2])
                } else null
                "C" -> PresetEntry('C', -1, 0, "Custom...")
                else -> null
            }
        }
    }

    fun getCurrentPreset(): Int = nativeGetCurrentPreset(handle)

    fun selectPreset(presetId: Int) = nativeSelectPreset(handle, presetId)

    fun selectParams(encoded: String): Boolean = nativeSelectParams(handle, encoded)

    fun getConfig(which: Int): Array<String> = nativeGetConfig(handle, which)

    fun applyConfig(which: Int, values: Array<String>): String? =
        nativeApplyConfig(handle, which, values)

    fun requestKeys(): List<KeyButton> {
        return nativeRequestKeys(handle).mapNotNull { line ->
            val parts = line.split('\t', limit = 2)
            val btn = parts.getOrNull(0)?.toIntOrNull() ?: return@mapNotNull null
            val lbl = parts.getOrNull(1) ?: ""
            KeyButton(btn, lbl)
        }
    }

    fun serialise(): String? = nativeSerialise(handle)

    fun deserialise(saved: String): String? = nativeDeserialise(handle, saved)

    fun getCapabilities(): IntArray = nativeGetCapabilities(handle)

    // Callbacks invoked from C++ JNI (android.cpp)
    @Suppress("unused")
    fun drawRect(x: Int, y: Int, w: Int, h: Int, colour: Int) =
        host.drawRect(x, y, w, h, colour)

    @Suppress("unused")
    fun drawLine(x1: Int, y1: Int, x2: Int, y2: Int, colour: Int) =
        host.drawLine(x1, y1, x2, y2, colour)

    @Suppress("unused")
    fun drawThickLine(thickness: Float, x1: Float, y1: Float, x2: Float, y2: Float, colour: Int) =
        host.drawThickLine(thickness, x1, y1, x2, y2, colour)

    @Suppress("unused")
    fun drawPoly(coords: IntArray, fillColour: Int, outlineColour: Int) =
        host.drawPoly(coords, fillColour, outlineColour)

    @Suppress("unused")
    fun drawCircle(cx: Int, cy: Int, radius: Int, fillColour: Int, outlineColour: Int) =
        host.drawCircle(cx, cy, radius, fillColour, outlineColour)

    @Suppress("unused")
    fun drawText(x: Int, y: Int, fontType: Int, fontSize: Int, align: Int, colour: Int, text: String) =
        host.drawText(x, y, fontType, fontSize, align, colour, text)

    @Suppress("unused")
    fun clip(x: Int, y: Int, w: Int, h: Int) = host.clip(x, y, w, h)

    @Suppress("unused")
    fun unclip() = host.unclip()

    @Suppress("unused")
    fun startDraw() = host.startDraw()

    @Suppress("unused")
    fun endDraw() = host.endDraw()

    @Suppress("unused")
    fun drawUpdate(x: Int, y: Int, w: Int, h: Int) = host.drawUpdate(x, y, w, h)

    @Suppress("unused")
    fun blitterNew(id: Int, w: Int, h: Int) = host.blitterNew(id, w, h)

    @Suppress("unused")
    fun blitterFree(id: Int) = host.blitterFree(id)

    @Suppress("unused")
    fun blitterSave(id: Int, x: Int, y: Int) = host.blitterSave(id, x, y)

    @Suppress("unused")
    fun blitterLoad(id: Int, x: Int, y: Int) = host.blitterLoad(id, x, y)

    @Suppress("unused")
    fun setStatusBar(text: String) = host.setStatusBar(text)

    @Suppress("unused")
    fun setPalette(argb: IntArray) = host.setPalette(argb)

    @Suppress("unused")
    fun setTimerActive(active: Boolean) = host.setTimerActive(active)

    @Suppress("unused")
    fun onRecentType(gameName: String, encoded: String, label: String) =
        host.onRecentType(gameName, encoded, label)

    @Suppress("unused")
    fun onStateChanged(canUndo: Boolean, canRedo: Boolean, status: Int) =
        host.onStateChanged(canUndo, canRedo, status)

    companion object {
        init {
            System.loadLibrary("puzzles")
        }

        const val LEFT_BUTTON = 0x0200
        const val MIDDLE_BUTTON = 0x0201
        const val RIGHT_BUTTON = 0x0202
        const val LEFT_DRAG = 0x0203
        const val MIDDLE_DRAG = 0x0204
        const val RIGHT_DRAG = 0x0205
        const val LEFT_RELEASE = 0x0206
        const val MIDDLE_RELEASE = 0x0207
        const val RIGHT_RELEASE = 0x0208

        const val ALIGN_VNORMAL = 0x000
        const val ALIGN_VCENTRE = 0x100
        const val ALIGN_HLEFT = 0x000
        const val ALIGN_HCENTRE = 0x001
        const val ALIGN_HRIGHT = 0x002

        const val FONT_FIXED = 0
        const val FONT_VARIABLE = 1

        const val CFG_SETTINGS = 0
        const val CFG_SEED = 1
        const val CFG_DESC = 2
        const val CFG_PREFS = 3

        fun listGames(): List<GameInfo> {
            return nativeListGames().mapIndexedNotNull { idx, line ->
                val parts = line.split('\t')
                if (parts.size < 4) return@mapIndexedNotNull null
                GameInfo(
                    index = idx,
                    name = parts[0],
                    canSolve = parts[1] == "1",
                    canConfigure = parts[2] == "1",
                    wantsStatusbar = parts[3] == "1"
                )
            }
        }

        @JvmStatic private external fun nativeListGames(): Array<String>
        @JvmStatic private external fun nativeCreate(bridge: NativeBridge, prefsDir: String): Long
        @JvmStatic private external fun nativeDestroy(handle: Long)
        @JvmStatic private external fun nativeLoadGame(handle: Long, gameIndex: Int, darkMode: Boolean): Boolean
        @JvmStatic private external fun nativeResize(handle: Long, widthPx: Int, heightPx: Int, dpr: Double): IntArray
        @JvmStatic private external fun nativeRedraw(handle: Long, force: Boolean)
        @JvmStatic private external fun nativeSendKey(handle: Long, x: Int, y: Int, key: Int): Int
        @JvmStatic private external fun nativeTimerTick(handle: Long, dtSeconds: Float)
        @JvmStatic private external fun nativeNewGame(handle: Long)
        @JvmStatic private external fun nativeRestartGame(handle: Long)
        @JvmStatic private external fun nativeUndo(handle: Long)
        @JvmStatic private external fun nativeRedo(handle: Long)
        @JvmStatic private external fun nativeSolve(handle: Long): String?
        @JvmStatic private external fun nativeSetDarkMode(handle: Long, dark: Boolean)
        @JvmStatic private external fun nativeGetPresets(handle: Long): Array<String>
        @JvmStatic private external fun nativeGetCurrentPreset(handle: Long): Int
        @JvmStatic private external fun nativeSelectPreset(handle: Long, presetId: Int)
        @JvmStatic private external fun nativeSelectParams(handle: Long, encoded: String): Boolean
        @JvmStatic private external fun nativeGetConfig(handle: Long, which: Int): Array<String>
        @JvmStatic private external fun nativeApplyConfig(handle: Long, which: Int, values: Array<String>): String?
        @JvmStatic private external fun nativeRequestKeys(handle: Long): Array<String>
        @JvmStatic private external fun nativeSerialise(handle: Long): String?
        @JvmStatic private external fun nativeDeserialise(handle: Long, saved: String): String?
        @JvmStatic private external fun nativeGetCapabilities(handle: Long): IntArray
    }
}

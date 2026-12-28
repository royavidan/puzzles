package com.sgtpuzzles.app

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.util.AttributeSet
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import kotlin.math.abs

class PuzzleView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0
) : View(context, attrs, defStyleAttr) {

    var onPointerEvent: ((x: Int, y: Int, button: Int) -> Unit)? = null
    var onSurfaceSizeChanged: ((w: Int, h: Int) -> Unit)? = null
    var secondaryClickMode: Boolean = false

    private var palette: IntArray = intArrayOf(Color.DKGRAY)
    private var bitmap: Bitmap? = null
    private var backCanvas: Canvas? = null
    private val blitters = HashMap<Int, Bitmap>()
    private var clipSaved = false
    private var offsetX = 0f
    private var offsetY = 0f

    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
    }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }

    private val handler = Handler(Looper.getMainLooper())
    private val touchSlop = ViewConfiguration.get(context).scaledTouchSlop
    private var downX = 0f
    private var downY = 0f
    private var activeButton = NativeBridge.LEFT_BUTTON
    private var pointerActive = false
    private var longPressTriggered = false

    private val longPressRunnable = Runnable {
        if (pointerActive && !longPressTriggered) {
            longPressTriggered = true
            val px = (downX - offsetX).toInt()
            val py = (downY - offsetY).toInt()
            // Cancel initial left press if needed and emit secondary button
            activeButton = if (secondaryClickMode) {
                NativeBridge.LEFT_BUTTON
            } else {
                NativeBridge.RIGHT_BUTTON
            }
            onPointerEvent?.invoke(px, py, activeButton)
        }
    }

    fun setPalette(argb: IntArray) {
        palette = argb
        if (palette.isNotEmpty()) {
            setBackgroundColor(palette[0])
        }
    }

    fun ensureBackingStore(w: Int, h: Int) {
        if (w <= 0 || h <= 0) return
        val cur = bitmap
        if (cur != null && cur.width == w && cur.height == h) return
        cur?.recycle()
        val bm = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        bitmap = bm
        backCanvas = Canvas(bm)
        updateOffsets()
    }

    private fun updateOffsets() {
        val bm = bitmap ?: return
        offsetX = ((width - bm.width) / 2f).coerceAtLeast(0f)
        offsetY = ((height - bm.height) / 2f).coerceAtLeast(0f)
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        if (w > 0 && h > 0) {
            onSurfaceSizeChanged?.invoke(w, h)
            updateOffsets()
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (palette.isNotEmpty()) {
            canvas.drawColor(palette[0])
        }
        val bm = bitmap ?: return
        updateOffsets()
        canvas.drawBitmap(bm, offsetX, offsetY, null)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val bm = bitmap ?: return false
        val px = (event.x - offsetX).toInt().coerceIn(0, bm.width - 1)
        val py = (event.y - offsetY).toInt().coerceIn(0, bm.height - 1)

        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downX = event.x
                downY = event.y
                pointerActive = true
                longPressTriggered = false
                activeButton = if (secondaryClickMode) {
                    NativeBridge.RIGHT_BUTTON
                } else {
                    NativeBridge.LEFT_BUTTON
                }
                handler.postDelayed(
                    longPressRunnable,
                    ViewConfiguration.getLongPressTimeout().toLong()
                )
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                if (!pointerActive) return false
                if (!longPressTriggered &&
                    (abs(event.x - downX) > touchSlop || abs(event.y - downY) > touchSlop)
                ) {
                    handler.removeCallbacks(longPressRunnable)
                    onPointerEvent?.invoke((downX - offsetX).toInt(), (downY - offsetY).toInt(), activeButton)
                    longPressTriggered = true
                }
                if (longPressTriggered) {
                    val dragBtn = if (activeButton == NativeBridge.RIGHT_BUTTON) {
                        NativeBridge.RIGHT_DRAG
                    } else {
                        NativeBridge.LEFT_DRAG
                    }
                    onPointerEvent?.invoke(px, py, dragBtn)
                }
                return true
            }
            MotionEvent.ACTION_UP -> {
                handler.removeCallbacks(longPressRunnable)
                if (!pointerActive) return false
                pointerActive = false
                if (!longPressTriggered) {
                    onPointerEvent?.invoke(px, py, activeButton)
                }
                val relBtn = if (activeButton == NativeBridge.RIGHT_BUTTON) {
                    NativeBridge.RIGHT_RELEASE
                } else {
                    NativeBridge.LEFT_RELEASE
                }
                onPointerEvent?.invoke(px, py, relBtn)
                return true
            }
            MotionEvent.ACTION_CANCEL -> {
                handler.removeCallbacks(longPressRunnable)
                pointerActive = false
                return true
            }
        }
        return super.onTouchEvent(event)
    }

    private fun colourAt(index: Int): Int {
        return if (index in palette.indices) palette[index] else Color.MAGENTA
    }

    fun startDraw() {
        // Offscreen canvas is already ready.
    }

    fun endDraw() {
        invalidate()
    }

    fun drawUpdate(x: Int, y: Int, w: Int, h: Int) {
        invalidate()
    }

    fun clip(x: Int, y: Int, w: Int, h: Int) {
        val c = backCanvas ?: return
        if (clipSaved) {
            c.restore()
            clipSaved = false
        }
        c.save()
        clipSaved = true
        c.clipRect(x, y, x + w, y + h)
    }

    fun unclip() {
        val c = backCanvas ?: return
        if (clipSaved) {
            c.restore()
            clipSaved = false
        }
    }

    fun drawRect(x: Int, y: Int, w: Int, h: Int, colour: Int) {
        val c = backCanvas ?: return
        fillPaint.color = colourAt(colour)
        c.drawRect(x.toFloat(), y.toFloat(), (x + w).toFloat(), (y + h).toFloat(), fillPaint)
    }

    fun drawLine(x1: Int, y1: Int, x2: Int, y2: Int, colour: Int) {
        val c = backCanvas ?: return
        strokePaint.color = colourAt(colour)
        strokePaint.strokeWidth = 1f
        c.drawLine(x1 + 0.5f, y1 + 0.5f, x2 + 0.5f, y2 + 0.5f, strokePaint)
    }

    fun drawThickLine(thickness: Float, x1: Float, y1: Float, x2: Float, y2: Float, colour: Int) {
        val c = backCanvas ?: return
        strokePaint.color = colourAt(colour)
        strokePaint.strokeWidth = thickness.coerceAtLeast(1f)
        c.drawLine(x1, y1, x2, y2, strokePaint)
    }

    fun drawPoly(coords: IntArray, fillColour: Int, outlineColour: Int) {
        val c = backCanvas ?: return
        if (coords.size < 4) return
        val path = Path()
        path.moveTo(coords[0].toFloat(), coords[1].toFloat())
        var i = 2
        while (i + 1 < coords.size) {
            path.lineTo(coords[i].toFloat(), coords[i + 1].toFloat())
            i += 2
        }
        path.close()
        if (fillColour >= 0) {
            fillPaint.color = colourAt(fillColour)
            c.drawPath(path, fillPaint)
        }
        if (outlineColour >= 0) {
            strokePaint.color = colourAt(outlineColour)
            strokePaint.strokeWidth = 1f
            c.drawPath(path, strokePaint)
        }
    }

    fun drawCircle(cx: Int, cy: Int, radius: Int, fillColour: Int, outlineColour: Int) {
        val c = backCanvas ?: return
        if (fillColour >= 0) {
            fillPaint.color = colourAt(fillColour)
            c.drawCircle(cx.toFloat(), cy.toFloat(), radius.toFloat(), fillPaint)
        }
        if (outlineColour >= 0) {
            strokePaint.color = colourAt(outlineColour)
            strokePaint.strokeWidth = 1f
            c.drawCircle(cx.toFloat(), cy.toFloat(), radius.toFloat(), strokePaint)
        }
    }

    fun drawText(x: Int, y: Int, fontType: Int, fontSize: Int, align: Int, colour: Int, text: String) {
        val c = backCanvas ?: return
        textPaint.color = colourAt(colour)
        textPaint.textSize = fontSize.toFloat()
        textPaint.typeface = if (fontType == NativeBridge.FONT_FIXED) {
            Typeface.MONOSPACE
        } else {
            Typeface.SANS_SERIF
        }
        textPaint.textAlign = when (align and 0x00F) {
            NativeBridge.ALIGN_HCENTRE -> Paint.Align.CENTER
            NativeBridge.ALIGN_HRIGHT -> Paint.Align.RIGHT
            else -> Paint.Align.LEFT
        }
        val drawY = if ((align and NativeBridge.ALIGN_VCENTRE) != 0) {
            val fm = textPaint.fontMetrics
            y - (fm.ascent + fm.descent) / 2f
        } else {
            y.toFloat()
        }
        c.drawText(text, x.toFloat(), drawY, textPaint)
    }

    fun blitterNew(id: Int, w: Int, h: Int) {
        if (w > 0 && h > 0) {
            blitters[id] = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        }
    }

    fun blitterFree(id: Int) {
        blitters.remove(id)?.recycle()
    }

    fun blitterSave(id: Int, x: Int, y: Int) {
        val src = bitmap ?: return
        val dst = blitters[id] ?: return
        val dstCanvas = Canvas(dst)
        val srcRect = Rect(x, y, x + dst.width, y + dst.height)
        val dstRect = Rect(0, 0, dst.width, dst.height)
        dstCanvas.drawBitmap(src, srcRect, dstRect, null)
    }

    fun blitterLoad(id: Int, x: Int, y: Int) {
        val dst = backCanvas ?: return
        val src = blitters[id] ?: return
        dst.drawBitmap(src, x.toFloat(), y.toFloat(), null)
    }

    fun releaseResources() {
        handler.removeCallbacks(longPressRunnable)
        blitters.values.forEach { it.recycle() }
        blitters.clear()
        bitmap?.recycle()
        bitmap = null
        backCanvas = null
    }
}

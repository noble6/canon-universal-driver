// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec

import android.app.Activity
import android.graphics.Color
import android.graphics.Paint
import android.graphics.pdf.PdfDocument
import android.os.Bundle
import android.os.CancellationSignal
import android.os.ParcelFileDescriptor
import android.print.PageRange
import android.print.PrintAttributes
import android.print.PrintDocumentAdapter
import android.print.PrintDocumentInfo
import android.print.PrintManager
import java.io.FileOutputStream

/**
 * A ruler sheet for lining up labels: lines every 10 mm from each paper
 * edge with mm ticks.  It always prints at actual size, with the saved
 * offsets and scale, so it shows where things really land.
 */
object AlignmentPage {
    const val TITLE = "IVEC Print alignment page"

    fun print(a: Activity) {
        a.getSystemService(PrintManager::class.java).print(TITLE, object : PrintDocumentAdapter() {
            private var attrs: PrintAttributes? = null

            override fun onLayout(old: PrintAttributes?, new: PrintAttributes, cancel: CancellationSignal?,
                                  cb: LayoutResultCallback, extras: Bundle?) {
                attrs = new
                cb.onLayoutFinished(PrintDocumentInfo.Builder("alignment.pdf")
                    .setContentType(PrintDocumentInfo.CONTENT_TYPE_DOCUMENT).setPageCount(1).build(), old != new)
            }

            override fun onWrite(pages: Array<out PageRange>?, out: ParcelFileDescriptor, cancel: CancellationSignal?,
                                 cb: WriteResultCallback) {
                val ms = attrs?.mediaSize ?: PrintAttributes.MediaSize.ISO_A4
                val portrait = if (ms.isPortrait) ms else ms.asPortrait()
                val w = portrait.widthMils * 72 / 1000
                val h = portrait.heightMils * 72 / 1000
                val doc = PdfDocument()
                val page = doc.startPage(PdfDocument.PageInfo.Builder(w, h, 1).create())
                draw(page.canvas, w.toFloat(), h.toFloat())
                doc.finishPage(page)
                try {
                    FileOutputStream(out.fileDescriptor).use { doc.writeTo(it) }
                    cb.onWriteFinished(arrayOf(PageRange.ALL_PAGES))
                } catch (e: Exception) {
                    cb.onWriteFailed(e.message)
                } finally {
                    doc.close()
                }
            }
        }, PrintAttributes.Builder().setColorMode(PrintAttributes.COLOR_MODE_MONOCHROME).build())
    }

    private fun draw(c: android.graphics.Canvas, w: Float, h: Float) {
        val mm = 72f / 25.4f
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.BLACK; strokeWidth = 0.5f; textSize = 7f }
        // a line every 10 mm across the page, labelled with its distance from the paper edge
        var v = 10
        while (v * mm < w) {
            c.drawLine(v * mm, 0f, v * mm, h, p)
            c.drawText("$v", v * mm + 1.5f, 40 * mm - 2f, p)
            v += 10
        }
        v = 10
        while (v * mm < h) {
            c.drawLine(0f, v * mm, w, v * mm, p)
            c.drawText("$v", 31 * mm, v * mm - 1.5f, p)
            v += 10
        }
        // mm ticks along the 40 mm lines
        for (t in 0..(w / mm).toInt()) c.drawLine(t * mm, 40 * mm, t * mm, 40 * mm + if (t % 5 == 0) 3 * mm else 1.5f * mm, p)
        for (t in 0..(h / mm).toInt()) c.drawLine(30 * mm, t * mm, 30 * mm + if (t % 5 == 0) 3 * mm else 1.5f * mm, t * mm, p)
        p.textSize = 9f
        val lines = listOf(
            "IVEC Print alignment page. Every line is printed 10, 20, 30... mm from the paper's top or left edge.",
            "Measure from the paper edge to the 50 mm lines. If a line lands at 51 mm, set that offset to -1 mm.",
            "If the 50 and 250 mm lines are not 200 mm apart, adjust the scale. Lines closer than 3 to 5 mm to an",
            "edge are cut off by the printer: that part of the sheet cannot be printed without borderless paper.")
        val bg = Paint().apply { color = Color.WHITE }
        lines.forEachIndexed { i, s ->
            val y = 115 * mm + i * 12f
            c.drawRect(44 * mm, y - 9f, w - 12 * mm, y + 3f, bg)
            c.drawText(s, 45 * mm, y, p)
        }
    }
}

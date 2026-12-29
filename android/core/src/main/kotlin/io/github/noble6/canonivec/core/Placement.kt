// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec.core

/** An affine map, x' = a x + b y + c, y' = d x + e y + f. */
class Affine(val a: Double, val b: Double, val c: Double, val d: Double, val e: Double, val f: Double) {
    /** This map, then [o]. */
    fun then(o: Affine) = Affine(
        o.a * a + o.b * d, o.a * b + o.b * e, o.a * c + o.b * f + o.c,
        o.d * a + o.e * d, o.d * b + o.e * e, o.d * c + o.e * f + o.f)

    fun map(x: Double, y: Double) = Pair(a * x + b * y + c, d * x + e * y + f)

    companion object {
        fun translate(x: Double, y: Double) = Affine(1.0, 0.0, x, 0.0, 1.0, y)
        fun scale(x: Double, y: Double, cx: Double = 0.0, cy: Double = 0.0) =
            Affine(x, 0.0, cx - x * cx, 0.0, y, cy - y * cy)
        /** Clockwise quarter turn of a page [h] points high (y down), keeping it in positive space. */
        fun quarter(h: Double) = Affine(0.0, -1.0, h, 1.0, 0.0, 0.0)
    }
}

/**
 * Where a page goes on the paper.
 *
 * Fit (the default) shrinks the whole page into the printable area, so
 * nothing is cut off.  Actual size keeps the page 1:1 on the sheet, the page
 * centred on the paper, so labels and forms land where they were designed;
 * whatever lies in the printer's unprintable margins is cut off.  Both take
 * an extra scale per axis (around the page centre) and an offset in mm.
 */
data class Placement(
    val actualSize: Boolean = false,
    val offsetXmm: Double = 0.0,
    val offsetYmm: Double = 0.0,
    val scaleX: Double = 1.0,
    val scaleY: Double = 1.0,
) {
    /**
     * Page points (y down, as PdfRenderer uses them) to print-area pixels.
     * [outW] x [outH] is the print area at [res] dpi; [turn180] turns the
     * result for backs that must print upside down.
     */
    fun transform(pageW: Double, pageH: Double, size: PaperSize, res: Int, outW: Int, outH: Int,
                  turn180: Boolean = false): Affine {
        var m = Affine.translate(0.0, 0.0)
        var w = pageW
        var h = pageH
        // a landscape page on portrait paper is turned a quarter
        if ((pageW > pageH) != (outW > outH) && pageW != pageH) {
            m = m.then(Affine.quarter(pageH))
            w = pageH; h = pageW
        }
        m = m.then(Affine.scale(scaleX, scaleY, w / 2, h / 2))
        val k = res / 72.0
        m = if (actualSize) {
            // centre the page on the paper, then paper points to print-area pixels
            val (ox, oy) = origin(size, k, outW, outH)
            m.then(Affine.translate((size.widthPt - w) / 2 - ox, (size.heightPt - h) / 2 - oy))
                .then(Affine.scale(k, k))
        } else {
            val kx = outW / w
            val ky = outH / h
            val s = if (size.borderless) maxOf(kx, ky) else minOf(kx, ky)
            m.then(Affine.scale(s, s)).then(Affine.translate((outW - w * s) / 2, (outH - h * s) / 2))
        }
        m = m.then(Affine.translate(offsetXmm * res / 25.4, offsetYmm * res / 25.4))
        if (turn180) m = m.then(Affine(-1.0, 0.0, outW.toDouble(), 0.0, -1.0, outH.toDouble()))
        return m
    }

    /** The paper point (points from the top-left corner) at the print area's top-left pixel. */
    private fun origin(size: PaperSize, k: Double, outW: Int, outH: Int): Pair<Double, Double> {
        if (!size.borderless) return Pair(size.imageable[0], size.heightPt - size.imageable[3])
        // borderless: the area runs past the edges, by the model's overhang (1/100 mm: top left bottom right)
        val oh = size.overhang
        val left = oh?.let { it[1] / 100.0 * 72 / 25.4 } ?: ((outW / k - size.widthPt) / 2)
        val top = oh?.let { it[0] / 100.0 * 72 / 25.4 } ?: ((outH / k - size.heightPt) / 2)
        return Pair(-left, -top)
    }
}

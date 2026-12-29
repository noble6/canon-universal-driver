// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec.core

import java.io.File
import kotlin.math.abs
import kotlin.test.Test
import kotlin.test.assertTrue

class PlacementTest {
    private val db = ModelDatabase.parse(File(System.getProperty("models.json")).readText())
    private val ts200 = db.byId("canonts200")!!
    private val a4 = ts200.size("A4")!!
    private val mm = 600 / 25.4

    private fun near(want: Double, got: Double, what: String) =
        assertTrue(abs(want - got) < 0.01, "$what: want $want, got $got")

    private fun at(p: Placement, x: Double, y: Double, pageW: Double = 595.0, pageH: Double = 842.0, turn: Boolean = false) =
        p.transform(pageW, pageH, a4, 600, a4.printW, a4.printH, turn).map(x, y)

    @Test fun fitShrinksTheWholePageIntoThePrintableArea() {
        // what the app always did: 576 pt wide area / 595 pt page
        val k = 4800.0 / 595.0
        val (x, y) = at(Placement(), 595.0, 842.0)
        near(4800.0, x, "right edge")
        near((6826 + 842 * k) / 2, y, "bottom edge")
    }

    @Test fun actualSizeKeepsEveryPointWhereItIsOnThePaper() {
        val p = Placement(actualSize = true)
        // the top-left corner of the printable area (9.64 pt from the left, 8.5 pt from the top)
        val (x0, y0) = at(p, 9.64, 842.0 - 833.5)
        near(0.0, x0, "x0"); near(0.0, y0, "y0")
        // a label 100 mm down the sheet lands 100 mm further down than one at 10 mm: no creep
        val (_, ya) = at(p, 100.0, 10 * 72 / 25.4)
        val (_, yb) = at(p, 100.0, 100 * 72 / 25.4)
        near(90 * mm, yb - ya, "90 mm apart")
    }

    @Test fun offsetsAreMillimetresOnThePaper() {
        val (x, y) = at(Placement(actualSize = true), 100.0, 100.0)
        val (x2, y2) = at(Placement(actualSize = true, offsetXmm = 1.5, offsetYmm = -2.0), 100.0, 100.0)
        near(1.5 * mm, x2 - x, "x offset"); near(-2.0 * mm, y2 - y, "y offset")
    }

    @Test fun scalingIsIndependentAndAroundThePageCentre() {
        val p = Placement(actualSize = true, scaleX = 1.0, scaleY = 0.98)
        val (xc, yc) = at(Placement(actualSize = true), 297.5, 421.0)
        val (xs, ys) = at(p, 297.5, 421.0)
        near(xc, xs, "centre x"); near(yc, ys, "centre y")
        val (_, yTop) = at(p, 297.5, 21.0)
        near(0.98 * 400 * 600 / 72, ys - yTop, "400 pt above the centre, scaled")
        val (xr, _) = at(p, 397.5, 421.0)
        near(100 * 600 / 72.0, xr - xs, "x unscaled")
    }

    @Test fun smallerPagesAreCentredOnTheSheet() {
        // an A5 page (420 x 595 pt) in actual size: its centre at the sheet's centre
        val (x, y) = at(Placement(actualSize = true), 210.0, 297.5, 420.0, 595.0)
        val (xs, ys) = at(Placement(actualSize = true), 297.5, 421.0)
        near(xs, x, "x"); near(ys, y, "y")
    }

    @Test fun turnedBacksAreTurnedOnThePrintArea() {
        val (x, y) = at(Placement(actualSize = true), 100.0, 100.0)
        val (xt, yt) = at(Placement(actualSize = true), 100.0, 100.0, turn = true)
        near(a4.printW - x, xt, "x"); near(a4.printH - y, yt, "y")
    }

    @Test fun landscapePagesAreTurnedAQuarter() {
        // landscape A4 page: its top-left corner goes to the sheet's top-right
        val (x, y) = at(Placement(actualSize = true), 0.0, 0.0, 842.0, 595.0)
        val (xr, yr) = at(Placement(actualSize = true), 595.0, 0.0)
        near(xr, x, "x"); near(yr, y, "y")
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec

import android.content.Context
import android.hardware.usb.UsbDevice
import io.github.noble6.canonivec.core.ModelDatabase
import io.github.noble6.canonivec.core.NetPrinter
import io.github.noble6.canonivec.core.PrinterLink

/** A printer the app knows: on USB, or added by its network address. */
sealed class Dev {
    /** Stable id for the print framework and the settings. */
    abstract val localId: String
    abstract val name: String
    abstract fun open(ctx: Context): PrinterLink
}

class UsbDev(val device: UsbDevice) : Dev() {
    override val localId get() = "%04x:%04x".format(device.vendorId, device.productId)
    override val name get() = device.productName?.trim().orEmpty()
    override fun open(ctx: Context) = UsbPrinter.open(ctx, device)
}

class NetDev(val host: String, val deviceId: String) : Dev() {
    override val localId get() = "net:$host"
    override val name get() = ModelDatabase.field(deviceId, "MDL").orEmpty()
    override fun open(ctx: Context) = NetPrinter(host, sockets = Wifi.sockets(ctx))
}

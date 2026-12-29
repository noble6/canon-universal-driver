// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec

import android.content.Context
import io.github.noble6.canonivec.core.Model
import io.github.noble6.canonivec.core.ModelDatabase
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.locks.ReentrantLock

/** Model database, printer identification and the per-printer settings. */
object Printers {
    @Volatile private var database: ModelDatabase? = null
    private val deviceIds = ConcurrentHashMap<String, String>()

    /** One job or maintenance command at a time per app. */
    val usbLock = ReentrantLock()

    fun db(ctx: Context): ModelDatabase = database ?: synchronized(this) {
        database ?: ModelDatabase.parse(ctx.assets.open("ivec_models.json").bufferedReader().use { it.readText() })
            .also { database = it }
    }

    fun prefs(ctx: Context) = ctx.getSharedPreferences("printers", Context.MODE_PRIVATE)

    /** Stable id of a printer for the print framework. */
    fun localId(d: Dev) = d.localId

    fun list(ctx: Context): List<Dev> = UsbPrinter.list(ctx).map(::UsbDev) + network(ctx)

    fun find(ctx: Context, localId: String): Dev? = list(ctx).firstOrNull { it.localId == localId }

    fun hasPermission(ctx: Context, d: Dev) = d !is UsbDev || UsbPrinter.usb(ctx).hasPermission(d.device)

    /** Network printers added in the app, stored as "host device-id". */
    private fun network(ctx: Context) = prefs(ctx).getStringSet("network", emptySet())!!.sorted()
        .map { NetDev(it.substringBefore(' '), it.substringAfter(' ', "")) }

    private fun saveNetwork(ctx: Context, l: List<NetDev>) =
        prefs(ctx).edit().putStringSet("network", l.map { "${it.host} ${it.deviceId}" }.toSet()).apply()

    fun addNetwork(ctx: Context, d: NetDev) = saveNetwork(ctx, network(ctx).filter { it.host != d.host } + d)

    fun removeNetwork(ctx: Context, d: NetDev) = saveNetwork(ctx, network(ctx).filter { it.host != d.host })

    /** The printer needs a page format this driver does not have yet (unless a profile was chosen by hand). */
    fun unsupported(ctx: Context, d: Dev): Boolean =
        forcedModel(ctx, d) == null && model(ctx, d).generic && ModelDatabase.isBjRasterOnly(deviceId(ctx, d) ?: "")

    const val UNSUPPORTED = "This printer is not supported yet: it only takes Canon's older BJRaster3 page format."

    /** Saved page placement for [model]; [scaling] ("fit" / "actual") overrides the saved mode for one job. */
    fun placement(ctx: Context, model: Model, scaling: String? = null): io.github.noble6.canonivec.core.Placement {
        val p = prefs(ctx)
        fun num(k: String, def: Double) = p.getString("$k:${model.id}", null)?.toDoubleOrNull() ?: def
        return io.github.noble6.canonivec.core.Placement(
            actualSize = (scaling ?: p.getString("scaling:${model.id}", "fit")) == "actual",
            offsetXmm = num("offsetX", 0.0), offsetYmm = num("offsetY", 0.0),
            scaleX = num("scaleX", 100.0) / 100, scaleY = num("scaleY", 100.0) / 100)
    }

    /** The printer's IEEE 1284 device ID, read once per connection. */
    fun deviceId(ctx: Context, d: Dev): String? {
        if (d is NetDev) return d.deviceId.ifEmpty { null }
        d as UsbDev
        deviceIds[d.device.deviceName]?.let { return it }
        if (!hasPermission(ctx, d) || !usbLock.tryLock()) return null
        return try {
            UsbPrinter.open(ctx, d.device).use { it.deviceId() }.takeIf { it.isNotEmpty() }?.also { deviceIds[d.device.deviceName] = it }
        } catch (e: Exception) {
            null
        } finally {
            usbLock.unlock()
        }
    }

    fun rememberDeviceId(d: android.hardware.usb.UsbDevice, id: String) { if (id.isNotEmpty()) deviceIds[d.deviceName] = id }

    /** Profile chosen by hand (like `canonctl setup --model`), or null for automatic. */
    fun forcedModel(ctx: Context, d: Dev): String? = prefs(ctx).getString("model:${localId(d)}", null)

    fun setForcedModel(ctx: Context, d: Dev, id: String?) {
        prefs(ctx).edit().apply { if (id == null) remove("model:${localId(d)}") else putString("model:${localId(d)}", id) }.apply()
    }

    fun model(ctx: Context, d: Dev): Model {
        val db = db(ctx)
        forcedModel(ctx, d)?.let { id -> db.byId(id)?.let { return it } }
        deviceId(ctx, d)?.let { return db.forDeviceId(it) }
        // before USB access is granted only the product name is known
        val name = d.name
        return db.models.firstOrNull { !it.generic && it.model.equals(name, ignoreCase = true) }
            ?: db.forDeviceId("MFG:Canon;CMD:IVEC;SOJ:CHMP;MDL:$name;")
    }

    fun displayName(ctx: Context, d: Dev): String {
        val m = model(ctx, d)
        return if (m.generic) "Canon ${d.name.ifEmpty { "printer" }}" else "Canon ${m.model}"
    }
}

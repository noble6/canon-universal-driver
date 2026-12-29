// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.util.Log
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import io.github.noble6.canonivec.core.Maintenance
import io.github.noble6.canonivec.core.Model
import io.github.noble6.canonivec.core.NetPrinter
import java.io.ByteArrayOutputStream
import java.util.UUID

/** Connected printers, USB access, profile choice and maintenance. */
class MainActivity : Activity() {
    private companion object {
        // some ROMs let the user switch off network access per app, which looks like "not found"
        const val HINT = "Check that the phone is on the printer's Wi-Fi and that IVEC Print has network access in its app info."
    }

    private lateinit var col: LinearLayout
    private val pad get() = (16 * resources.displayMetrics.density).toInt()

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) = refresh()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        col = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(pad, pad, pad, pad) }
        setContentView(ScrollView(this).apply { fitsSystemWindows = true; addView(col) })
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1)
    }

    override fun onResume() {
        super.onResume()
        val f = IntentFilter().apply {
            addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
            addAction(UsbPrinter.ACTION_PERMISSION)
        }
        registerReceiver(receiver, f, if (android.os.Build.VERSION.SDK_INT >= 33) RECEIVER_NOT_EXPORTED else 0)
        refresh()
    }

    override fun onPause() {
        super.onPause()
        unregisterReceiver(receiver)
    }

    private fun text(t: CharSequence, size: Float = 15f, bold: Boolean = false) = TextView(this).apply {
        text = t; textSize = size; setPadding(0, pad / 4, 0, pad / 4)
        if (bold) setTypeface(typeface, android.graphics.Typeface.BOLD)
    }

    private fun button(t: String, f: () -> Unit) = Button(this).apply { text = t; setOnClickListener { f() } }

    private fun refresh() {
        col.removeAllViews()
        col.addView(text("IVEC Print", 22f, true))
        col.addView(text("Prints to Canon PIXMA, MAXIFY and G series inkjets over USB or Wi-Fi, from any app's " +
            "Print menu. Turn on \"IVEC Print\" under Printing in the system settings once, then pick your printer " +
            "in the print dialog. Paper type and quality are under More options."))
        col.addView(button("Open printing settings") {
            try { startActivity(Intent(Settings.ACTION_PRINT_SETTINGS)) }
            catch (e: Exception) { startActivity(Intent(Settings.ACTION_SETTINGS)) }
        })

        col.addView(button("Find Wi-Fi printers") { findNetworkPrinters() })
        col.addView(button("Add a Wi-Fi printer by address") { addNetworkPrinter() })

        val devices = Printers.list(this)
        if (devices.isEmpty()) {
            col.addView(text("No Canon printer found. Connect it with a USB cable (a USB-C or OTG adapter on " +
                "phones) and switch it on, or find it on your Wi-Fi.", bold = true))
            return
        }
        for (d in devices) printerCard(d)
    }

    private fun findNetworkPrinters() {
        Toast.makeText(this, "Searching the Wi-Fi network...", Toast.LENGTH_LONG).show()
        Thread {
            val found = try { Wifi.find(this) } catch (e: Exception) {
                Log.w("IvecPrint", "Wi-Fi search failed", e)
                emptyMap()
            }
            found?.forEach { (host, id) -> Printers.addNetwork(this, NetDev(host, id)) }
            val msg = when {
                found == null -> "Not connected to Wi-Fi"
                found.isEmpty() -> "No Canon printer found. $HINT"
                else -> "Added " + found.values.joinToString { io.github.noble6.canonivec.core.ModelDatabase.field(it, "MDL") ?: "printer" }
            }
            runOnUiThread { Toast.makeText(this, msg, Toast.LENGTH_LONG).show(); if (!isFinishing && !isDestroyed) refresh() }
        }.start()
    }

    private fun addNetworkPrinter() {
        val edit = android.widget.EditText(this).apply { hint = "192.168.1.20"; isSingleLine = true }
        AlertDialog.Builder(this).setTitle("Printer's IP address")
            .setMessage("Find it in the printer's network settings printout or in your router. The phone must be on the same network.")
            .setView(edit)
            .setPositiveButton("Add") { _, _ -> lookUp(edit.text.toString().trim()) }
            .setNegativeButton("Cancel", null).show()
    }

    private fun lookUp(host: String) {
        if (host.isEmpty() || !host.matches(Regex("[A-Za-z0-9.-]+"))) {
            Toast.makeText(this, "That is not an address", Toast.LENGTH_LONG).show()
            return
        }
        Toast.makeText(this, "Asking $host...", Toast.LENGTH_SHORT).show()
        Thread {
            val id = try { NetPrinter.queryDeviceId(host, sockets = Wifi.sockets(this)) } catch (e: Exception) { null }
            val msg = when {
                id == null -> "No printer answered at $host. $HINT"
                !id.contains("IVEC") -> "The printer at $host does not speak IVEC"
                else -> { Printers.addNetwork(this, NetDev(host, id)); "Printer added" }
            }
            runOnUiThread { Toast.makeText(this, msg, Toast.LENGTH_LONG).show(); if (!isFinishing) refresh() }
        }.start()
    }

    private fun printerCard(d: Dev) {
        col.addView(text(Printers.displayName(this, d), 19f, true).apply { setPadding(0, pad, 0, 0) })
        if (!Printers.hasPermission(this, d)) {
            col.addView(text("IVEC Print needs permission to use this USB device."))
            col.addView(button("Allow USB access") { UsbPrinter.requestPermission(this, (d as UsbDev).device) })
            return
        }
        if (d is NetDev) {
            col.addView(text("Wi-Fi: ${d.host}"))
            col.addView(button("Remove this printer") { Printers.removeNetwork(this, d); refresh() })
        }
        if (Printers.unsupported(this, d)) col.addView(text(Printers.UNSUPPORTED, bold = true))
        val model = Printers.model(this, d)
        val devId = Printers.deviceId(this, d) ?: ""
        val profile = when {
            Printers.forcedModel(this, d) != null -> "${model.model} (chosen by hand)"
            model.id == "generic" -> "Generic (not in the model list)"
            model.id == "generic-v1" -> "Generic for older models (not in the model list)"
            else -> model.model
        }
        col.addView(text("Profile: $profile"))
        if (d is UsbDev) {
            val status = text("Status: checking...")
            col.addView(status)
            checkStatus(d, status)
        }

        defaults(model)

        // profile override, like canonctl setup --model
        val db = Printers.db(this)
        val choices = listOf<Model?>(null) + db.models.sortedBy { it.model.lowercase() }
        val sp = Spinner(this)
        sp.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item,
            choices.map { it?.let { m -> m.model } ?: "Automatic (from the printer's device ID)" })
        sp.setSelection(choices.indexOfFirst { it?.id == Printers.forcedModel(this, d) }.coerceAtLeast(0), false)
        sp.onItemSelectedListener = object : android.widget.AdapterView.OnItemSelectedListener {
            override fun onItemSelected(p: android.widget.AdapterView<*>?, v: View?, pos: Int, id: Long) {
                val newId = choices[pos]?.id
                if (newId != Printers.forcedModel(this@MainActivity, d)) {
                    Printers.setForcedModel(this@MainActivity, d, newId)
                    refresh()
                }
            }
            override fun onNothingSelected(p: android.widget.AdapterView<*>?) {}
        }
        col.addView(text("Printer profile", bold = true))
        col.addView(sp)

        maintenance(d, model)

        col.addView(text("Device ID", bold = true))
        col.addView(text(devId.ifEmpty { "(not available)" }, 12f).apply { setTextIsSelectable(true) })
    }

    /** Default paper type and quality for every print (the print dialog's More options can change them per job). */
    private fun defaults(model: Model) {
        val prefs = Printers.prefs(this)
        col.addView(text("Print settings", 17f, true).apply { setPadding(0, pad, 0, 0) })

        fun spinner(label: String, keys: List<String?>, names: List<String>, current: String?, save: (String?) -> Unit) {
            col.addView(text(label))
            val sp = Spinner(this)
            sp.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, names)
            sp.setSelection(keys.indexOf(current).coerceAtLeast(0), false)
            sp.onItemSelectedListener = object : android.widget.AdapterView.OnItemSelectedListener {
                override fun onItemSelected(p: android.widget.AdapterView<*>?, v: View?, pos: Int, id: Long) = save(keys[pos])
                override fun onNothingSelected(p: android.widget.AdapterView<*>?) {}
            }
            col.addView(sp)
        }

        val levels = buildList {
            if (model.hasDraft) add("draft" to "Draft (plain paper, faster, less ink)")
            add("normal" to "Normal")
            if (model.hasHigh) add("high" to "High")
        }
        spinner("Print quality", levels.map { it.first }, levels.map { it.second },
            prefs.getString("quality:${model.id}", "normal")) { prefs.edit().putString("quality:${model.id}", it).apply() }

        val media = listOf<String?>(null) + model.media.map { it.name }
        spinner("Paper type", media, listOf("Automatic (plain paper, photo paper for borderless sizes)") + model.media.map { it.text },
            prefs.getString("media:${model.id}", null)) { v ->
            prefs.edit().apply { if (v == null) remove("media:${model.id}") else putString("media:${model.id}", v) }.apply()
        }
        spinner("Scaling", listOf("fit", "actual"), listOf("Fit to printable area (nothing is cut off)",
            "Actual size, 100% (for labels and forms)"), prefs.getString("scaling:${model.id}", "fit")) {
            prefs.edit().putString("scaling:${model.id}", it).apply()
        }
        col.addView(text("Fine adjustment (mm and %). Measure with the alignment page.", 13f))
        fun number(label: String, key: String, def: String) {
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            row.addView(text(label), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            row.addView(android.widget.EditText(this).apply {
                setText(prefs.getString("$key:${model.id}", def))
                inputType = android.text.InputType.TYPE_CLASS_NUMBER or android.text.InputType.TYPE_NUMBER_FLAG_DECIMAL or
                    android.text.InputType.TYPE_NUMBER_FLAG_SIGNED
                isSingleLine = true
                addTextChangedListener(object : android.text.TextWatcher {
                    override fun afterTextChanged(s: android.text.Editable) {
                        val v = s.toString().trim().replace(',', '.')
                        if (v.isEmpty()) prefs.edit().remove("$key:${model.id}").apply()
                        else if (v.toDoubleOrNull() != null) prefs.edit().putString("$key:${model.id}", v).apply()
                    }
                    override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
                    override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
                })
            }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            col.addView(row)
        }
        number("Move right (mm, minus = left)", "offsetX", "0")
        number("Move down (mm, minus = up)", "offsetY", "0")
        number("Width (%)", "scaleX", "100")
        number("Height (%)", "scaleY", "100")
        col.addView(button("Print alignment page") { AlignmentPage.print(this) })
        col.addView(text("These apply to every print. Paper type, quality and scaling can also be changed per print " +
            "under More options in the print dialog.", 13f))
    }

    private fun maintenance(d: Dev, model: Model) {
        col.addView(text("Maintenance", 17f, true).apply { setPadding(0, pad, 0, 0) })
        val groupNames = mapOf("all" to "All inks", "group1" to "Black", "group2" to "Color")
        val cleaningGroups = model.inkGroups("Cleaning", "regular").ifEmpty { listOf("all") }
        val inkSpinner = Spinner(this)
        if (model.maintStyle != "bjl" && cleaningGroups.size > 1) {
            inkSpinner.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item,
                cleaningGroups.map { groupNames[it] ?: it })
            col.addView(text("Ink for cleaning"))
            col.addView(inkSpinner)
        }
        fun group(op: String, type: String): String? {
            val g = cleaningGroups.getOrNull(inkSpinner.selectedItemPosition.coerceAtLeast(0)) ?: "all"
            val ok = model.inkGroups(op, type)
            return if (ok.isEmpty() || g in ok) g else "all"
        }

        val row = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        fun add(label: String, op: String, type: String, confirm: String? = null, grouped: Boolean = false) {
            if (!model.supports(op, type)) return
            row.addView(button(label) {
                val go = { run(d, model, label, op, type, if (grouped) group(op, type) else null) }
                if (confirm == null) go()
                else AlertDialog.Builder(this).setTitle(label).setMessage(confirm)
                    .setPositiveButton("Start") { _, _ -> go() }.setNegativeButton("Cancel", null).show()
            }, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        }
        add("Nozzle check", "TestPrint", "nozzle_check")
        add("Cleaning", "Cleaning", "regular", grouped = true)
        add("Deep cleaning", "Cleaning", "deep", "Deep cleaning uses more ink. Do it only when a nozzle check " +
            "still shows gaps after a normal cleaning.", grouped = true)
        add("Ink flush", "Cleaning", "choke", "Ink flush uses a lot of ink and fills the maintenance cartridge " +
            "faster. Only use it when deep cleaning did not help.", grouped = true)
        add("Roller cleaning", "RollerCleaning", "roller", "Remove all paper from the rear tray first.")
        add("Bottom plate cleaning", "RollerCleaning", "platen", "Fold an A4 or Letter sheet in half lengthwise, " +
            "unfold it and load it in the rear tray with the fold facing away from you.")
        Maintenance.alignmentType(model)?.let { add("Print head alignment", "TestPrint", it) }
        col.addView(row)
        if (model.maintStyle == "bjl") {
            col.addView(text("This printer only takes cleaning and nozzle check from a computer or phone. " +
                "Do the rest from the printer's own menu.", 13f))
        }
    }

    private fun run(d: Dev, model: Model, label: String, op: String, type: String, group: String?) {
        Thread {
            val msg = try {
                val bytes = ByteArrayOutputStream().also {
                    Maintenance.write(it, model, op, type, group, "urn:uuid:" + UUID.randomUUID())
                }.toByteArray()
                if (!Printers.usbLock.tryLock()) throw Exception("The printer is busy with a job")
                try {
                    d.open(this).use { p ->
                        p.ensureListening()
                        p.output { false }.write(bytes)
                    }
                } finally {
                    Printers.usbLock.unlock()
                }
                "$label sent"
            } catch (e: Exception) {
                "$label failed: ${e.message}"
            }
            runOnUiThread { Toast.makeText(this, msg, Toast.LENGTH_LONG).show() }
        }.start()
    }

    private fun checkStatus(d: Dev, view: TextView) {
        Thread {
            val msg = if (!Printers.usbLock.tryLock()) "Printing" else try {
                d.open(this).use { p ->
                    p.ensureListening()
                    p.lastStatus?.message ?: "Ready (no status channel)"
                }
            } catch (e: Exception) {
                "Unavailable (${e.message})"
            } finally {
                Printers.usbLock.unlock()
            }
            runOnUiThread { view.text = "Status: $msg" }
        }.start()
    }
}

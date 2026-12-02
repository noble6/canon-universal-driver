// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec.core

import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.IOException
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import javax.net.SocketFactory

class JobCancelledException : IOException("cancelled")

/** A connection to a printer, over USB or the network. */
interface PrinterLink : AutoCloseable {
    val lastStatus: PrinterStatus?
    var onStatus: ((PrinterStatus) -> Unit)?
    fun startStatusReader()
    /** Make sure the printer takes a new job. */
    fun ensureListening()
    fun output(cancelled: () -> Boolean): OutputStream
    fun cancelOnPrinter(service: String, jobId: String)
}

/** A printer on the network: the IVEC stream on raw port 9100 (JetDirect). */
class NetPrinter(
    private val host: String,
    private val port: Int = 9100,
    private val drainMs: Long = 30000,
    private val sockets: SocketFactory = SocketFactory.getDefault(),
) : PrinterLink {
    @Volatile override var lastStatus: PrinterStatus? = null
        private set
    override var onStatus: ((PrinterStatus) -> Unit)? = null
    @Volatile private var socket: Socket? = null

    override fun startStatusReader() {}

    /** Every printer job gets its own connection. */
    override fun ensureListening() {
        finish()
        var s: Socket? = null
        try {
            s = sockets.createSocket()
            s.connect(InetSocketAddress(host, port), 8000)
        } catch (e: IOException) {
            s?.close()
            throw IOException("cannot reach the printer at $host", e)
        }
        s.soTimeout = 1000
        socket = s
        lastStatus = null
        Thread({ read(s) }, "ivec-net-status").apply { isDaemon = true; start() }
    }

    /** Status documents, if the printer sends any; also keeps the receive side drained. */
    private fun read(s: Socket) {
        val feed = StatusFeed()
        val buf = ByteArray(4096)
        try {
            val inp = s.getInputStream()
            while (true) {
                val n = try { inp.read(buf) } catch (e: SocketTimeoutException) { continue }
                if (n < 0) return
                feed.feed(buf, n)?.let { if (socket === s) { lastStatus = it; onStatus?.invoke(it) } }
            }
        } catch (e: IOException) {
            // closed
        } finally {
            synchronized(s) { (s as Object).notifyAll() }
            closeQuietly(s)
        }
    }

    /**
     * Writing blocks for as long as the printer takes no data (paper out),
     * so a watcher closes the connection when the job is cancelled.
     */
    override fun output(cancelled: () -> Boolean): OutputStream = object : OutputStream() {
        override fun write(b: Int) = write(byteArrayOf(b.toByte()), 0, 1)

        override fun write(b: ByteArray, off: Int, len: Int) {
            if (cancelled()) throw JobCancelledException()
            val s = socket ?: throw IOException("not connected")
            val done = java.util.concurrent.CountDownLatch(1)
            val watcher = Thread {
                while (!done.await(300, java.util.concurrent.TimeUnit.MILLISECONDS)) {
                    if (cancelled()) { closeQuietly(s); return@Thread }
                }
            }.apply { isDaemon = true; start() }
            try {
                s.getOutputStream().write(b, off, len)
            } catch (e: IOException) {
                if (cancelled()) throw JobCancelledException()
                throw IOException("connection to the printer lost", e)
            } finally {
                done.countDown()
                watcher.join()
            }
        }
    }

    /** There is no soft reset over the network: drop the connection, which ends the job. */
    override fun cancelOnPrinter(service: String, jobId: String) {
        socket?.let(::closeQuietly)
        socket = null
    }

    /** Close our side, then wait for the printer to take the rest (closing early would discard it). */
    private fun finish() {
        val s = socket ?: return
        val end = System.currentTimeMillis() + drainMs
        try { s.shutdownOutput() } catch (e: IOException) {}
        synchronized(s) {
            while (!s.isClosed) {
                val left = end - System.currentTimeMillis()
                if (left <= 0) break
                (s as Object).wait(minOf(left, 500L))
            }
        }
        closeQuietly(s)
        socket = null
    }

    override fun close() = finish()

    private fun closeQuietly(s: Socket) { try { s.close() } catch (e: IOException) {} }

    companion object {
        /** IEEE 1284 device ID over IPP, or null. */
        fun queryDeviceId(host: String, port: Int = 631, sockets: SocketFactory = SocketFactory.getDefault()): String? {
            val ipp = ByteArrayOutputStream()
            DataOutputStream(ipp).apply {
                fun attr(tag: Int, name: String, value: String) {
                    writeByte(tag); writeShort(name.length); writeBytes(name); writeShort(value.length); writeBytes(value)
                }
                writeShort(0x0101); writeShort(0x000b); writeInt(1); writeByte(1)
                attr(0x47, "attributes-charset", "utf-8")
                attr(0x48, "attributes-natural-language", "en")
                attr(0x45, "printer-uri", "ipp://$host/ipp/print")
                attr(0x44, "requested-attributes", "printer-device-id")
                writeByte(3)
            }
            sockets.createSocket().use { s ->
                s.connect(InetSocketAddress(host, port), 5000)
                s.soTimeout = 8000
                // HTTP/1.0 keeps the answer unchunked and ends it with the connection
                val head = "POST /ipp/print HTTP/1.0\r\nHost: $host:$port\r\nContent-Type: application/ipp\r\n" +
                    "Content-Length: ${ipp.size()}\r\nConnection: close\r\n\r\n"
                s.getOutputStream().apply { write(head.toByteArray() + ipp.toByteArray()); flush() }
                val got = ByteArrayOutputStream()
                val buf = ByteArray(4096)
                try {
                    while (got.size() < 65536) {
                        val n = s.getInputStream().read(buf)
                        if (n < 0) break
                        got.write(buf, 0, n)
                        parseDeviceId(got.toByteArray())?.let { return it }
                    }
                } catch (e: SocketTimeoutException) {}
                return parseDeviceId(got.toByteArray())
            }
        }

        /**
         * The IVEC printers among [hosts], as host to device ID: those with
         * port 9100 open that answer the device ID request.
         */
        fun find(hosts: Collection<String>, port: Int = 9100, ippPort: Int = 631,
                 sockets: SocketFactory = SocketFactory.getDefault()): Map<String, String> {
            val found = java.util.concurrent.ConcurrentSkipListMap<String, String>()
            val pool = Executors.newFixedThreadPool(48)
            for (h in hosts) pool.execute {
                try {
                    sockets.createSocket().use { it.connect(InetSocketAddress(h, port), 2000) }
                    val id = queryDeviceId(h, ippPort, sockets)
                    if (id != null && id.contains("MFG:Canon") && id.contains("IVEC")) found[h] = id
                } catch (e: IOException) {
                    // nothing there
                }
            }
            pool.shutdown()
            pool.awaitTermination(60, TimeUnit.SECONDS)
            return found
        }

        /** The other addresses on the /24 around [address]. */
        fun neighbours(address: String): List<String> {
            val net = address.substringBeforeLast('.')
            return (1..254).map { "$net.$it" }.filter { it != address }
        }

        private fun parseDeviceId(b: ByteArray): String? {
            val s = String(b, Charsets.ISO_8859_1)
            val name = "printer-device-id"
            val i = s.indexOf(name)
            if (i < 0 || i + name.length + 2 > b.size) return null
            val o = i + name.length
            val n = ((b[o].toInt() and 0xff) shl 8) or (b[o + 1].toInt() and 0xff)
            if (n == 0 || o + 2 + n > b.size) return null
            return s.substring(o + 2, o + 2 + n)
        }
    }
}

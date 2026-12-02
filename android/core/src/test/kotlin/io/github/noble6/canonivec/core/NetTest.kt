// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec.core

import java.net.ServerSocket
import java.util.concurrent.CompletableFuture
import java.util.concurrent.TimeUnit
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertTrue

/** The network transport against a fake printer on localhost. */
class NetTest {
    @Test fun slowPrinterGetsEveryByteAndStatusIsRead() {
        ServerSocket(0).use { srv ->
            val got = CompletableFuture<ByteArray>()
            Thread {
                srv.accept().use { s ->
                    s.getOutputStream().write("<cmd><ivec:status>processing</ivec:status></cmd>".toByteArray())
                    Thread.sleep(700)     // printer busy: the data waits in the socket
                    got.complete(s.getInputStream().readBytes())
                }
            }.start()
            val data = ByteArray(8_000_000) { (it * 31).toByte() }
            var seen: PrinterStatus? = null
            NetPrinter("localhost", srv.localPort).use { p ->
                p.onStatus = { seen = it }
                p.ensureListening()
                p.output { false }.write(data)
            }
            assertTrue(data.contentEquals(got.get(10, TimeUnit.SECONDS)))
            assertEquals("processing", seen?.status)
        }
    }

    @Test fun eachJobHasItsOwnConnection() {
        ServerSocket(0).use { srv ->
            val jobs = CompletableFuture<List<String>>()
            Thread { jobs.complete(List(2) { srv.accept().use { String(it.getInputStream().readBytes()) } }) }.start()
            NetPrinter("localhost", srv.localPort).use { p ->
                p.ensureListening(); p.output { false }.write("fronts".toByteArray())
                p.ensureListening(); p.output { false }.write("backs".toByteArray())
            }
            assertEquals(listOf("fronts", "backs"), jobs.get(10, TimeUnit.SECONDS))
        }
    }

    @Test fun cancelInterruptsABlockedWrite() {
        ServerSocket(0).use { srv ->
            Thread { try { srv.accept(); Thread.sleep(8000) } catch (e: Exception) {} }.apply { isDaemon = true }.start()
            val start = System.currentTimeMillis()
            val p = NetPrinter("localhost", srv.localPort)
            p.ensureListening()
            assertFailsWith<JobCancelledException> {
                p.output { System.currentTimeMillis() - start > 1000 }.write(ByteArray(64_000_000))
            }
            p.cancelOnPrinter("print", "00000002")
            p.close()
            assertTrue(System.currentTimeMillis() - start < 6000)
        }
    }

    @Test fun deviceIdOverIpp() {
        val id = "MFG:Canon;CMD:IVEC;SOJ:CHMP;MDL:G600 series;"
        ServerSocket(0).use { srv ->
            Thread {
                srv.accept().use { s ->
                    s.getInputStream().read(ByteArray(4096))
                    val name = "printer-device-id".toByteArray()
                    s.getOutputStream().write("HTTP/1.0 200 OK\r\n\r\n".toByteArray() + byteArrayOf(1, 1, 0, 0, 0, 0, 0, 1, 4, 0x41, 0, name.size.toByte()) +
                        name + byteArrayOf(0, id.length.toByte()) + id.toByteArray() + byteArrayOf(3))
                }
            }.start()
            assertEquals(id, NetPrinter.queryDeviceId("localhost", srv.localPort))
        }
    }

    @Test fun findsOnlyTheCanonPrinter() {
        val id = "MFG:Canon;CMD:IVEC;SOJ:CHMP;MDL:G3010 series;"
        ServerSocket(0).use { raw ->
            ServerSocket(0).use { ipp ->
                Thread {
                    ipp.accept().use { s ->
                        s.getInputStream().read(ByteArray(4096))
                        val name = "printer-device-id".toByteArray()
                        s.getOutputStream().write(name + byteArrayOf(0, id.length.toByte()) + id.toByteArray())
                    }
                }.start()
                // 127.0.0.1 listens; the reserved address has nothing
                assertEquals(mapOf("127.0.0.1" to id),
                    NetPrinter.find(listOf("127.0.0.1", "192.0.2.1"), raw.localPort, ipp.localPort))
            }
        }
        val n = NetPrinter.neighbours("192.168.114.2")
        assertEquals(253, n.size)
        assertTrue("192.168.114.1" in n && "192.168.114.2" !in n)
    }

    @Test fun bjRasterOnlyPrinters() {
        assertTrue(ModelDatabase.isBjRasterOnly("MFG:Canon;CMD:BJL,BJRaster3,BSCCe,IVEC,IVECPLI;MDL:G1000 series;"))
        assertFalse(ModelDatabase.isBjRasterOnly("MFG:Canon;CMD:IVEC;SOJ:CHMP;MDL:G600 series;"))
        val db = ModelDatabase.parse(java.io.File(System.getProperty("models.json")).readText())
        assertTrue(db.models.none { ModelDatabase.isBjRasterOnly(it.deviceId) })
    }
}

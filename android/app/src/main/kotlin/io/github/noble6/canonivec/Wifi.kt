// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.noble6.canonivec

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import io.github.noble6.canonivec.core.NetPrinter
import java.net.Inet4Address
import javax.net.SocketFactory

/**
 * The Wi-Fi (or wired) network the printer is on.  Connections are bound to
 * it, because Android sends everything over mobile data when the Wi-Fi has
 * no internet, as the printer's own Wireless Direct network does.
 */
object Wifi {
    @Suppress("DEPRECATION")
    private fun network(ctx: Context): Network? {
        val cm = ctx.getSystemService(ConnectivityManager::class.java)
        return cm.allNetworks.firstOrNull { n ->
            val c = cm.getNetworkCapabilities(n)
            c != null && !c.hasTransport(NetworkCapabilities.TRANSPORT_VPN) &&
                (c.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || c.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET))
        }
    }

    fun sockets(ctx: Context): SocketFactory = network(ctx)?.socketFactory ?: SocketFactory.getDefault()

    /** Canon IVEC printers on that network, or null when there is none. */
    fun find(ctx: Context): Map<String, String>? {
        val n = network(ctx) ?: return null
        val cm = ctx.getSystemService(ConnectivityManager::class.java)
        val own = cm.getLinkProperties(n)?.linkAddresses?.map { it.address }
            ?.filter { it is Inet4Address && it.isSiteLocalAddress }?.mapNotNull { it.hostAddress } ?: emptyList()
        return NetPrinter.find(own.flatMap { NetPrinter.neighbours(it) }, sockets = n.socketFactory)
    }
}

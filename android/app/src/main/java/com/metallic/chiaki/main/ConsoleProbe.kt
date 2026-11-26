// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

package com.metallic.chiaki.main

import android.util.Log
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException

/**
 * Asks one console directly (unicast discovery, works across subnets) whether it is on, like the
 * desktop app's consoleAnswersDiscovery: up to 1 s, the request resent every 250 ms.
 */
object ConsoleProbe
{
	private const val TAG = "ConsoleProbe"

	enum class State { READY, STANDBY, NO_ANSWER }

	data class Result(val state: State, val runningAppName: String? = null, val runningAppTitleId: String? = null)

	suspend fun probe(host: String, ps5: Boolean): Result = withContext(Dispatchers.IO) {
		val port = if(ps5) 9302 else 987
		val version = if(ps5) "00030010" else "00020020"
		val request = "SRCH * HTTP/1.1\ndevice-discovery-protocol-version:$version\n".toByteArray()
		try
		{
			DatagramSocket().use { socket ->
				socket.soTimeout = 250
				val address = InetAddress.getByName(host)
				val buf = ByteArray(2048)
				repeat(4) {
					socket.send(DatagramPacket(request, request.size, address, port))
					try
					{
						val packet = DatagramPacket(buf, buf.size)
						socket.receive(packet)
						return@withContext parse(String(packet.data, 0, packet.length))
					}
					catch(e: SocketTimeoutException) { }
				}
			}
		}
		catch(e: Exception)
		{
			Log.w(TAG, "Probe of $host failed: $e")
		}
		Result(State.NO_ANSWER)
	}

	private fun parse(reply: String): Result
	{
		val lines = reply.lines()
		val first = lines.firstOrNull() ?: ""
		val fields = lines.drop(1).mapNotNull { l ->
			val i = l.indexOf(':')
			if(i > 0) l.substring(0, i).trim().lowercase() to l.substring(i + 1).trim() else null
		}.toMap()
		val state = when
		{
			first.contains(" 200 ") -> State.READY
			first.contains(" 620 ") -> State.STANDBY
			else -> State.NO_ANSWER
		}
		return Result(state,
			fields["running-app-name"]?.takeIf { it.isNotEmpty() && state == State.READY },
			fields["running-app-titleid"]?.takeIf { it.isNotEmpty() && state == State.READY })
	}
}

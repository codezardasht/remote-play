// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

package com.metallic.chiaki.main

import androidx.lifecycle.ViewModel
import androidx.lifecycle.asLiveData
import androidx.lifecycle.viewModelScope
import com.metallic.chiaki.common.*
import com.metallic.chiaki.discovery.DiscoveryManager
import com.metallic.chiaki.discovery.serverMac
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

class MainViewModel(val database: AppDatabase, val preferences: Preferences): ViewModel()
{
	val discoveryManager = DiscoveryManager().also {
		it.active = preferences.discoveryEnabled
		viewModelScope.launch {
			it.discoveryActive.collect { active ->
				preferences.discoveryEnabled = active
			}
		}
	}

	// State of manually added consoles, asked directly: broadcast discovery doesn't reach other networks
	private val probes = MutableStateFlow<Map<Long, ConsoleProbe.Result>>(emptyMap())
	private var probeJob: Job? = null

	/** Checks the manually added consoles every few seconds while the console list is on screen */
	fun startProbing()
	{
		if(probeJob?.isActive == true) return
		probeJob = viewModelScope.launch {
			while(isActive)
			{
				val manualHosts = database.manualHostDao().getAll().first()
				val registered = database.registeredHostDao().getAll().first().associateBy { it.id }
				val results = manualHosts.map { m ->
					async {
						val ps5 = m.registeredHost?.let { registered[it] }?.target?.isPS5
						val r = if(ps5 != null) ConsoleProbe.probe(m.host, ps5)
						else ConsoleProbe.probe(m.host, true).takeIf { it.state != ConsoleProbe.State.NO_ANSWER }
							?: ConsoleProbe.probe(m.host, false)
						m.id to r
					}
				}.awaitAll().toMap()
				probes.value = results
				delay(3000)
			}
		}
	}

	fun stopProbing()
	{
		probeJob?.cancel()
		probeJob = null
	}

	val displayHosts by lazy {
		combine(
			database.manualHostDao().getAll(),
			database.registeredHostDao().getAll(),
			discoveryManager.discoveredHosts,
			probes
		) { manualHosts, registeredHosts, discoveredHosts, probeResults ->
			val macRegisteredHosts = registeredHosts.associateBy { it.serverMac }
			val idRegisteredHosts = registeredHosts.associateBy { it.id }
			discoveredHosts.map {
				DiscoveredDisplayHost(it.serverMac?.let { mac -> macRegisteredHosts[mac] }, it)
			} +
			manualHosts.map {
				ManualDisplayHost(it.registeredHost?.let { id -> idRegisteredHosts[id] }, it, probeResults[it.id])
			}
		}.asLiveData()
	}

	val discoveryActive by lazy {
		discoveryManager.discoveryActive.asLiveData()
	}

	fun deleteManualHost(manualHost: ManualHost)
	{
		viewModelScope.launch(Dispatchers.IO) {
			try {
				database.manualHostDao().delete(manualHost)
			} catch(_: Exception) {}
		}
	}

	override fun onCleared()
	{
		super.onCleared()
		discoveryManager.dispose()
	}
}

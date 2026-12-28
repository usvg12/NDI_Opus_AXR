package io.github.usvg12.lumaport.core

import android.content.Context
import android.media.AudioManager
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.Network
import android.net.nsd.NsdManager
import android.net.wifi.WifiManager
import android.os.Build
import io.github.usvg12.lumaport.BuildConfig
import io.github.usvg12.lumaport.engine.LumaEngine
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.io.File

/**
 * Everything that outlives the activity: the engine, the settings, the open screens, and the system services that
 * receiving depends on. Main thread only.
 */
class Receiver(context: Context, val scope: CoroutineScope = MainScope()) {
    val store = SettingsStore(File(context.filesDir, "settings.json"), scope)
    val library = NdiLibrary(File(context.filesDir, "ndi"))
    val engine = LumaEngine(
        LumaEngine.Config(
            filesDir = context.filesDir,
            cacheDir = context.cacheDir,
            receiverName = "LumaPort (${Build.MODEL})",
            version = BuildConfig.VERSION_NAME,
        ),
    )

    private val _visible = MutableStateFlow(false)
    /** Somebody can see the app. Without that there is no point in receiving. */
    val visible: StateFlow<Boolean> = _visible.asStateFlow()

    val stage = Stage(this)
    val sound = Sound(this, context.getSystemService(AudioManager::class.java))

    /** The NDI library finds sources through Android's own discovery service, which only runs while this exists. */
    @Suppress("unused")
    private val discoveryService: NsdManager? = context.getSystemService(NsdManager::class.java)
    private val wifi = context.applicationContext.getSystemService(WifiManager::class.java)
    private val lowLatency = wifi?.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "LumaPort:receive")?.apply { setReferenceCounted(false) }
    private val multicast = wifi?.createMulticastLock("LumaPort:discover")?.apply { setReferenceCounted(false) }

    private val connectivity = context.getSystemService(ConnectivityManager::class.java)
    private val addresses = MutableStateFlow(addressesOf(connectivity?.getLinkProperties(connectivity.activeNetwork)))

    init {
        sound.start()
        scope.launch {
            combine(store.settings.map { it.network }.distinctUntilChanged(), library.changes) { network, _ -> network }
                .collect { network -> engine.start(library.candidates(), network) }
        }
        scope.launch {
            visible.collectLatest { visible ->
                if (visible) {
                    lowLatency?.acquire()
                    multicast?.acquire()
                    engine.setDiscovering(true)
                } else {
                    store.save()
                    delay(Screen.LINGER_MS)
                    engine.setDiscovering(false)
                    multicast?.release()
                    lowLatency?.release()
                }
            }
        }
        scope.launch {
            // Another network, or a new address on the same one: what has been found so far may be wrong.
            addresses.drop(1).collectLatest { current ->
                delay(NETWORK_SETTLE_MS)
                if (current.isEmpty() || !visible.value) return@collectLatest
                engine.setDiscovering(true)
                stage.retry()
            }
        }
        connectivity?.registerDefaultNetworkCallback(object : ConnectivityManager.NetworkCallback() {
            override fun onLinkPropertiesChanged(network: Network, properties: LinkProperties) = addresses.update { addressesOf(properties) }
            override fun onLost(network: Network) = addresses.update { emptySet() }
        })
    }

    private fun addressesOf(properties: LinkProperties?): Set<String> = properties?.linkAddresses.orEmpty().mapTo(mutableSetOf()) { it.toString() }

    fun setVisible(visible: Boolean) {
        _visible.value = visible
    }

    private companion object {
        const val NETWORK_SETTLE_MS = 700L
    }
}

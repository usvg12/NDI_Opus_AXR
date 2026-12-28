package io.github.usvg12.lumaport.core

import android.os.Build
import io.github.usvg12.lumaport.BuildConfig
import io.github.usvg12.lumaport.engine.EngineState
import io.github.usvg12.lumaport.engine.ViewerStats
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement

/** Everything that helps to find out what is wrong, for the user to pass on. */
@Serializable
data class Report(
    val app: String,
    val device: String,
    val android: String,
    val visible: Boolean,
    val network: io.github.usvg12.lumaport.engine.NetworkSettings,
    val audioRoute: AudioRoute,
    val engine: EngineState,
    val screens: List<ScreenReport>,
) {
    @Serializable
    data class ScreenReport(val id: Int, val widthDp: Float, val flatDisplay: Boolean, val settings: JsonElement, val stats: ViewerStats)

    override fun toString() = json.encodeToString(serializer(), this)

    companion object {
        private val json = Json {
            prettyPrint = true
            encodeDefaults = true
        }

        fun of(receiver: Receiver) = Report(
            app = "LumaPort ${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE}, ${BuildConfig.BUILD_TYPE})",
            device = "${Build.MANUFACTURER} ${Build.MODEL} (${Build.SOC_MODEL})",
            android = "${Build.VERSION.RELEASE}, API ${Build.VERSION.SDK_INT}, ${Build.DISPLAY}",
            visible = receiver.visible.value,
            network = receiver.store.settings.value.network,
            audioRoute = receiver.store.settings.value.audioRoute,
            engine = receiver.engine.state.value,
            screens = receiver.stage.state.value.screens.map {
                ScreenReport(it.id, it.widthDp.value, it.flatDisplay, Json.parseToJsonElement(it.viewer.describeSettings().ifEmpty { "{}" }), it.viewer.stats())
            },
        )
    }
}

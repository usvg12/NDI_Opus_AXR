package io.github.usvg12.lumaport.core

import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import io.github.usvg12.lumaport.engine.TrackAudioOutput
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Plays the sound of the selected screen while the app is visible, and gives way to other apps that need to be heard. */
class Sound internal constructor(private val receiver: Receiver, private val audio: AudioManager) {
    private val _interrupted = MutableStateFlow(false)
    /** Another app has taken over the speakers. */
    val interrupted: StateFlow<Boolean> = _interrupted.asStateFlow()

    @Volatile private var output: TrackAudioOutput? = null
    /** Delay of the output itself, or negative if unknown. The engine reports that of direct output. */
    val outputLatencyMs: Double get() = output?.latencyMs ?: -1.0
    val outputUnderruns: Int get() = output?.underruns ?: 0

    private data class Playing(val screen: Screen, val route: AudioRoute)

    private val focus = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
        .setAudioAttributes(
            AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build(),
        )
        .setOnAudioFocusChangeListener { change -> _interrupted.value = change != AudioManager.AUDIOFOCUS_GAIN }
        .build()

    internal fun start() {
        receiver.scope.launch {
            combine(receiver.stage.state, receiver.visible, receiver.store.settings) { stage, visible, settings ->
                stage.selected?.takeIf { visible }?.let { Playing(it, settings.audioRoute) }
            }.distinctUntilChanged().collectLatest { playing ->
                if (playing != null) play(playing) else delay(Screen.LINGER_MS).also { audio.abandonAudioFocusRequest(focus) }
            }
        }
        receiver.scope.launch {
            combine(receiver.stage.state, interrupted) { stage, interrupted ->
                stage.screens.forEach { it.audible.value = it === stage.selected && !interrupted }
            }.collect {}
        }
    }

    /** Asks for the speakers back. */
    fun reclaim() {
        _interrupted.value = audio.requestAudioFocus(focus) != AudioManager.AUDIOFOCUS_REQUEST_GRANTED
    }

    private suspend fun play(playing: Playing) {
        val (screen, route) = playing
        reclaim()
        // Closing an output may take longer than the interface can wait, but the next must not begin before that.
        val closing = NonCancellable + Dispatchers.IO
        when (route) {
            AudioRoute.Screen -> {
                val track = TrackAudioOutput(screen.viewer, receiver.engine.audioRate)
                output = track
                try {
                    screen.soundPlace.collect { track.setPlacement(it) }
                } finally {
                    output = null
                    withContext(closing) { track.close() }
                }
            }
            AudioRoute.Direct -> {
                screen.viewer.setDirectAudio(true)
                try {
                    awaitCancellation()
                } finally {
                    withContext(closing) { screen.viewer.setDirectAudio(false) }
                }
            }
        }
    }
}

package io.github.usvg12.lumaport.core

import android.media.AudioTrack
import android.view.Surface
import io.github.usvg12.lumaport.engine.Content
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.StereoLayout
import io.github.usvg12.lumaport.engine.ViewerState
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.plus

/** Everything about one screen at one moment. */
data class ScreenState(
    val source: NdiSource,
    val viewer: ViewerState,
    val settings: SourceSettings,
    val detectFormat: Boolean = true,
) {
    private val content get() = viewer.video?.content?.takeIf { detectFormat } ?: Content()
    private val named get() = content.takeIf { it.reason == Content.Reason.Name } ?: Content()

    // A name such as "Camera SBS" is meant as an instruction. A picture that merely looks like 3D may as well be
    // a split screen, so that only leads to a question.
    val layout: StereoLayout get() = settings.layout ?: named.layout
    val projection: Projection get() = settings.projection ?: named.projection

    /** A 3D format that the picture seems to have but is not shown in. */
    val suggestion: StereoLayout?
        get() = content.layout.takeIf { settings.layout == null && content.reason == Content.Reason.Picture && it != StereoLayout.Mono }

    /** Width divided by height of what one eye sees. */
    val aspectRatio: Float get() = viewer.video?.aspectRatio(layout) ?: (16f / 9)

    /** Parts of the picture may be transparent. */
    val seeThrough: Boolean get() = settings.cutout.key || (settings.cutout.useAlpha && viewer.video?.alpha == true)
}

/**
 * One screen: it shows a source according to that source's settings, for as long as somebody can see it.
 *
 * To be used from the main thread.
 */
class Screen internal constructor(
    private val receiver: Receiver,
    source: NdiSource,
    sizeDp: Float,
    /** Where it stands among the others. It keeps its place when they are closed. */
    val slot: Int,
) {
    val viewer = receiver.engine.createViewer()
    val id: Int get() = viewer.id

    private val scope: CoroutineScope = receiver.scope + Job(receiver.scope.coroutineContext[Job])
    private val source = MutableStateFlow(source)

    val state: StateFlow<ScreenState> =
        combine(viewer.state, this.source, receiver.store.settings) { viewer, shown, settings ->
            // Until the engine has caught up, what it reports is about the previous source.
            val current = if (viewer.source == shown) viewer else ViewerState(id, PlayerState.Connecting, source = shown)
            ScreenState(shown, current, settings.of(shown), settings.detectFormat)
        }.stateIn(scope, SharingStarted.Eagerly, initialState(source))

    /** In Full Space: how long the longer side of the picture is. */
    val sizeDp = MutableStateFlow(sizeDp)

    /** Gives an audio track its place in the room. Null where there is no such thing. */
    val soundPlace = MutableStateFlow<((AudioTrack) -> Unit)?>(null)

    /** Where the picture is at the moment. */
    private data class Display(val owner: Any, val flat: Boolean)
    private val display = MutableStateFlow<Display?>(null)
    val flatDisplay: Boolean get() = display.value?.flat == true

    internal val audible = MutableStateFlow(true)

    init {
        scope.launch {
            combine(state, display, audible) { state, _, _ -> apply(state) }.collect {}
        }
        scope.launch {
            combine(display, receiver.visible) { display, visible -> display != null && visible }.distinctUntilChanged().collectLatest { watched ->
                // Moving between spaces takes the picture away for a moment. That is no reason to disconnect.
                if (!watched) delay(LINGER_MS)
                viewer.setActive(watched)
            }
        }
        show(source)
    }

    private fun initialState(source: NdiSource) = receiver.store.settings.value.let {
        ScreenState(source, ViewerState(viewer.id, PlayerState.Connecting, source = source), it.of(source), it.detectFormat)
    }

    /** The engine ignores whatever is not a change. */
    private fun apply(state: ScreenState) {
        viewer.setPlayback(state.settings.playback)
        viewer.setPicture(state.settings.picture.copy(layout = state.layout, flatDisplay = flatDisplay))
        viewer.setCutout(state.settings.cutout)
        viewer.setSound(state.settings.sound.let { it.copy(muted = it.muted || !audible.value) })
    }

    fun show(source: NdiSource) {
        this.source.value = source
        // Before opening, because some settings would otherwise take another connection.
        apply(initialState(source))
        viewer.open(source)
    }

    /** Changes how the current source is shown, now and in future. */
    fun change(edit: (SourceSettings) -> SourceSettings) =
        receiver.store.update { it.with(source.value, edit(it.of(source.value))) }

    /**
     * Shows the picture on [surface]. When it moves from one place to another, the new one may well turn up before
     * the old one goes away; [owner] tells them apart. A [flat] display cannot show a different picture to each eye.
     */
    fun attach(owner: Any, surface: Surface, flat: Boolean) {
        display.value = Display(owner, flat)
        apply(state.value)
        viewer.setSurface(surface)
    }

    /** When this returns, the surface of [owner] is no longer in use. */
    fun detach(owner: Any) {
        if (display.value?.owner !== owner) return
        display.value = null
        soundPlace.value = null
        viewer.setSurface(null)
    }

    internal fun close() {
        scope.cancel()
        display.value = null
        viewer.setSurface(null)
        // Taking leave of a sender may take a moment.
        receiver.scope.launch(Dispatchers.IO + NonCancellable) { viewer.close() }
    }

    companion object {
        const val LINGER_MS = 3000L
    }
}

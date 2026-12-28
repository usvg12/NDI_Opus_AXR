package io.github.usvg12.lumaport.core

import io.github.usvg12.lumaport.engine.NdiSource
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.flatMapLatest
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch

/** The screens that are open, and which of them is being listened to and adjusted. Main thread only. */
class Stage internal constructor(private val receiver: Receiver) {
    data class State(val screens: List<Screen> = emptyList(), val selected: Screen? = null)

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state.asStateFlow()

    val canAdd: Boolean get() = state.value.screens.size < MAX_SCREENS

    @OptIn(ExperimentalCoroutinesApi::class)
    private suspend fun saveOpenScreens() = _state.flatMapLatest { state ->
        if (state.screens.isEmpty()) flowOf(emptyList())
        else combine(state.screens.map { s -> combine(s.state, s.widthDp) { shown, width -> SavedScreen(shown.source, width) } }) { it.toList() }
    }.collectLatest { open -> receiver.store.update { it.copy(screens = open) } }

    init {
        receiver.store.settings.value.screens.take(MAX_SCREENS).forEach { add(it.source, it.widthDp) }
        select(state.value.screens.firstOrNull())
        receiver.scope.launch { saveOpenScreens() }
    }

    /** Shows a source on the selected screen, or on a new one if there is none or [onNewScreen] asks for it. */
    fun open(source: NdiSource, onNewScreen: Boolean = false) {
        val (screens, selected) = state.value
        val showing = screens.find { it.state.value.source.name == source.name }
        when {
            showing != null -> {
                select(showing)
                // Choosing it again must help if there is no picture. By now it may also have another address.
                if (!showing.state.value.viewer.shown) showing.show(source)
            }
            selected != null && !(onNewScreen && canAdd) -> selected.show(source)
            else -> select(add(source, DEFAULT_SCREEN_WIDTH))
        }
    }

    private fun add(source: NdiSource, widthDp: Float): Screen {
        val taken = state.value.screens.map { it.slot }
        val screen = Screen(receiver, source, widthDp, slot = (0 until MAX_SCREENS).first { it !in taken })
        _state.value = state.value.copy(screens = state.value.screens + screen)
        return screen
    }

    fun select(screen: Screen?) {
        _state.value = state.value.copy(selected = screen)
    }

    fun close(screen: Screen) {
        val (screens, selected) = state.value
        val index = screens.indexOf(screen)
        if (index < 0) return
        val rest = screens - screen
        _state.value = State(rest, if (selected === screen) rest.getOrNull(minOf(index, rest.lastIndex)) else selected)
        screen.close()
    }

    /** The network is back, or something else has improved. */
    internal fun retry() = state.value.screens.forEach { it.viewer.retry() }

    companion object {
        const val MAX_SCREENS = 4
    }
}

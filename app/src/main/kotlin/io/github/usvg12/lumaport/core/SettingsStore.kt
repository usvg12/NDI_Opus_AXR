package io.github.usvg12.lumaport.core

import android.util.AtomicFile
import android.util.Log
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import java.io.File
import java.io.FileNotFoundException
import java.io.IOException

/** Keeps the settings in memory, where they can change as fast as a slider moves, and writes them out soon after. */
class SettingsStore(file: File, scope: CoroutineScope) {
    private val file = AtomicFile(file)
    private val _settings = MutableStateFlow(read())
    val settings: StateFlow<AppSettings> = _settings.asStateFlow()

    private val writing = Mutex()
    private var written = _settings.value

    init {
        scope.launch {
            _settings.collectLatest {
                delay(SAVE_DELAY_MS)
                save()
            }
        }
    }

    fun update(change: (AppSettings) -> AppSettings) = _settings.update(change)

    /** Writes now instead of soon. */
    suspend fun save() = withContext(Dispatchers.IO) {
        writing.withLock {
            val settings = _settings.value
            if (settings == written) return@withLock
            try {
                val stream = file.startWrite()
                try {
                    stream.write(json.encodeToString(AppSettings.serializer(), settings).encodeToByteArray())
                    file.finishWrite(stream)
                    written = settings
                } catch (e: IOException) {
                    file.failWrite(stream)
                    throw e
                }
            } catch (e: IOException) {
                Log.w(TAG, "Could not save the settings", e)
            }
        }
    }

    private fun read(): AppSettings = try {
        json.decodeFromString(AppSettings.serializer(), file.readFully().decodeToString())
    } catch (_: FileNotFoundException) {
        AppSettings()
    } catch (e: IOException) {
        Log.w(TAG, "Could not read the settings, starting afresh", e)
        AppSettings()
    } catch (e: IllegalArgumentException) {  // Including every way in which JSON can be wrong.
        Log.w(TAG, "The settings are damaged, starting afresh", e)
        AppSettings()
    }

    private companion object {
        const val TAG = "SettingsStore"
        const val SAVE_DELAY_MS = 500L
        val json = Json {
            ignoreUnknownKeys = true
            coerceInputValues = true
        }
    }
}

package io.github.usvg12.lumaport.core

import android.content.ContentResolver
import android.net.Uri
import android.os.Build
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException

/**
 * Finds the NDI runtime. It comes with the NDI SDK under a licence of its own, so the app may have been built
 * without it; the user can supply it afterwards.
 */
class NdiLibrary(private val folder: File) {
    enum class ImportResult { Done, NotALibrary, WrongProcessor, Failed }

    private val _changes = MutableStateFlow(0)
    /** Counts how often there has been something new to load. */
    val changes: StateFlow<Int> = _changes.asStateFlow()

    /** Where to look: what the user has supplied goes before what the app came with. */
    fun candidates(): List<String> =
        imported().sortedByDescending { it.name }.map { it.path } + "libndi.so"

    fun hasImported() = imported().isNotEmpty()

    private fun imported(): List<File> = folder.listFiles { file -> file.name.matches(NAME) }.orEmpty().toList()

    suspend fun import(resolver: ContentResolver, uri: Uri): ImportResult = withContext(Dispatchers.IO) {
        folder.mkdirs()
        val incoming = File(folder, "incoming")
        try {
            val input = resolver.openInputStream(uri) ?: return@withContext ImportResult.Failed
            input.use { from ->
                incoming.delete()
                incoming.outputStream().use { from.copyTo(it) }
            }
            val header = incoming.inputStream().use { it.readNBytes(ELF_HEADER_SIZE) }
            val processor = processorOf(header) ?: return@withContext ImportResult.NotALibrary
            if (processor != Build.SUPPORTED_ABIS.firstOrNull()) return@withContext ImportResult.WrongProcessor
            // Android only loads code that can no longer be changed. A new name each time, because a library
            // that is already loaded would otherwise be handed out again.
            if (!incoming.setReadOnly()) throw IOException("Could not make $incoming read-only")
            val previous = imported()
            val number = (previous.mapNotNull { NAME.matchEntire(it.name)?.groupValues?.get(1)?.toIntOrNull() }.maxOrNull() ?: 0) + 1
            if (!incoming.renameTo(File(folder, "libndi-%06d.so".format(number)))) throw IOException("Could not rename $incoming")
            previous.forEach { it.delete() }  // One that is in use stays in memory until it no longer is.
            _changes.update { it + 1 }
            ImportResult.Done
        } catch (_: IOException) {
            ImportResult.Failed
        } catch (_: SecurityException) {  // The other app takes back its permission to read.
            ImportResult.Failed
        } finally {
            incoming.delete()
        }
    }

    suspend fun removeImported() = withContext(Dispatchers.IO) {
        imported().forEach { it.delete() }
        _changes.update { it + 1 }
    }

    companion object {
        private val NAME = Regex("""libndi-(\d+)\.so""")
        private const val ELF_HEADER_SIZE = 20

        /** The processor that a shared library is for, as Android calls it, or null if it is not a library. */
        fun processorOf(header: ByteArray): String? {
            fun at(i: Int) = header[i].toInt() and 0xFF
            val isElf = header.size >= ELF_HEADER_SIZE && at(0) == 0x7F && at(1) == 'E'.code && at(2) == 'L'.code && at(3) == 'F'.code
            if (!isElf || at(16) != 3) return null  // 3: shared object.
            return when (at(18) or (at(19) shl 8)) {
                0xB7 -> "arm64-v8a"
                0x28 -> "armeabi-v7a"
                0x3E -> "x86_64"
                0x03 -> "x86"
                else -> "unknown"
            }
        }
    }
}

package io.github.usvg12.lumaport.core

import android.content.ContentResolver
import android.net.Uri
import android.os.Build
import android.util.Log
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Finds the NDI runtime. It comes with the NDI SDK under a licence of its own, so the app may have been built
 * without it; the user can supply it afterwards.
 */
class NdiLibrary(private val folder: File) {
    enum class ImportResult { Done, NotNdi, WrongProcessor, Incomplete, Failed }

    private val importing = Mutex()

    private val _changes = MutableStateFlow(0)
    /** Counts how often there has been something new to load. */
    val changes: StateFlow<Int> = _changes.asStateFlow()

    /** Where to look: what the user has supplied goes before what the app came with. */
    fun candidates(): List<String> =
        imported().sortedByDescending { it.name }.map { it.path } + "libndi.so"

    fun hasImported() = imported().isNotEmpty()

    private fun imported(): List<File> = folder.listFiles { file -> file.name.matches(NAME) }.orEmpty().toList()

    /** Takes the place of what has been imported before, but only if it is fit for that. */
    suspend fun import(resolver: ContentResolver, uri: Uri): ImportResult = withContext(Dispatchers.IO) {
        importing.withLock { importTo(File(folder, "incoming")) { resolver.openInputStream(uri) } }
    }

    private fun importTo(incoming: File, open: () -> InputStream?): ImportResult {
        folder.mkdirs()
        try {
            val header = (open() ?: return ImportResult.Failed).use { from ->
                val header = from.readNBytes(ELF_HEADER_SIZE)
                // Before anything is copied, because somebody may have chosen a film by mistake.
                val processor = processorOf(header) ?: return ImportResult.NotNdi
                if (processor != Build.SUPPORTED_ABIS.firstOrNull()) return ImportResult.WrongProcessor
                incoming.delete()
                incoming.outputStream().use {
                    it.write(header)
                    from.copyTo(it)
                }
                header
            }
            if (incoming.length() < lengthOf(header)) return ImportResult.Incomplete
            if (!incoming.mentions(NDI_FUNCTION)) return ImportResult.NotNdi
            // Android only loads code that can no longer be changed. A new name each time, because a library
            // that is already loaded would otherwise be handed out again.
            if (!incoming.setReadOnly()) throw IOException("Could not make $incoming read-only")
            val previous = imported()
            val number = (previous.mapNotNull { NAME.matchEntire(it.name)?.groupValues?.get(1)?.toIntOrNull() }.maxOrNull() ?: 0) + 1
            if (!incoming.renameTo(File(folder, "libndi-${number.toString().padStart(6, '0')}.so"))) throw IOException("Could not rename $incoming")
            previous.forEach { it.delete() }  // One that is in use stays in memory until it no longer is.
            _changes.update { it + 1 }
            return ImportResult.Done
        } catch (e: IOException) {
            Log.w(TAG, "Could not import a library", e)
            return ImportResult.Failed
        } catch (e: RuntimeException) {  // What goes wrong in the app that has the file arrives here, whatever it is.
            Log.w(TAG, "Could not import a library", e)
            return ImportResult.Failed
        } finally {
            incoming.delete()
        }
    }

    suspend fun removeImported() = withContext(Dispatchers.IO) {
        imported().forEach { it.delete() }
        _changes.update { it + 1 }
    }

    companion object {
        private const val TAG = "NdiLibrary"
        private val NAME = Regex("""libndi-(\d+)\.so""")
        private const val ELF_HEADER_SIZE = 64
        private const val NDI_FUNCTION = "NDIlib_initialize"

        /** The processor that a shared library is for, as Android calls it, or null if it is not a library. */
        fun processorOf(header: ByteArray): String? {
            fun at(i: Int) = header[i].toInt() and 0xFF
            val isElf = header.size >= 20 && at(0) == 0x7F && at(1) == 'E'.code && at(2) == 'L'.code && at(3) == 'F'.code
            if (!isElf || at(16) != 3) return null  // 3: shared object.
            return when (at(18) or (at(19) shl 8)) {
                0xB7 -> "arm64-v8a"
                0x28 -> "armeabi-v7a"
                0x3E -> "x86_64"
                0x03 -> "x86"
                else -> "unknown"
            }
        }

        /** How long a library must be at least. It ends with a table of its contents, and the header says where that is. */
        fun lengthOf(header: ByteArray): Long {
            if (header.size < ELF_HEADER_SIZE) return Long.MAX_VALUE
            val numbers = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN)
            fun small(at: Int) = numbers.getShort(at).toLong() and 0xFFFF
            return if (header[4].toInt() == 2) numbers.getLong(0x28) + small(0x3A) * small(0x3C)  // 64 bits.
            else (numbers.getInt(0x20).toLong() and 0xFFFFFFFF) + small(0x2E) * small(0x30)
        }

        /** The first letter of [text] must not come again in it, so that there is no need to look back. */
        private fun File.mentions(text: String): Boolean = inputStream().buffered().use { stream ->
            var found = 0
            while (found < text.length) {
                val next = stream.read()
                if (next < 0) return false
                found = if (next == text[found].code) found + 1 else if (next == text[0].code) 1 else 0
            }
            true
        }
    }
}

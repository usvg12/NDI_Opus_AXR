package io.github.usvg12.lumaport.core

import android.app.Application
import android.net.Uri
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.core.NdiLibrary.ImportResult
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.runBlocking
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.runner.RunWith
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowBuild
import java.io.ByteArrayInputStream
import java.io.File
import java.io.FileNotFoundException
import java.io.IOException
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

@RunWith(AndroidJUnit4::class)
@Config(sdk = [35], application = Application::class)
class NdiLibraryTest {
    @get:Rule val temporary = TemporaryFolder()
    private val folder get() = File(temporary.root, "ndi")
    private val library by lazy { NdiLibrary(folder) }
    private val resolver = ApplicationProvider.getApplicationContext<Application>().contentResolver

    private fun elf(machine: Int, type: Int = 3, bits: Int = 64, text: String = "NDIlib_initialize") =
        ByteArray(64).also { header ->
            byteArrayOf(0x7F, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte()).copyInto(header)
            header[4] = (bits / 32).toByte()
            header[16] = type.toByte()
            header[18] = machine.toByte()
            // After the text, a table with two entries of 64 bytes.
            val numbers = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN)
            val table = 64 + text.length
            if (bits == 64) numbers.putLong(0x28, table.toLong()).putShort(0x3A, 64).putShort(0x3C, 2)
            else numbers.putInt(0x20, table).putShort(0x2E, 64).putShort(0x30, 2)
        } + text.toByteArray() + ByteArray(128)

    /** A library that can be told from others. */
    private fun ndi(name: String) = elf(0xB7, text = "malloc NNDIlib_initialize $name.")
    private fun File.isNamed(name: String) = " $name." in readText()

    private fun import(stream: InputStream): ImportResult = runBlocking {
        val uri = Uri.parse("content://files/libndi.so")
        shadowOf(resolver).registerInputStream(uri, stream)
        library.import(resolver, uri)
    }
    private fun import(content: ByteArray) = import(ByteArrayInputStream(content))

    @Before fun setUp() = ShadowBuild.setSupportedAbis(arrayOf("arm64-v8a", "armeabi-v7a"))

    @Test fun `looks into the app when nothing has been supplied`() {
        assertThat(library.candidates()).containsExactly("libndi.so")
        assertThat(library.hasImported()).isFalse()
    }

    @Test fun `takes a library, and replaces it under a new name`() {
        assertThat(import(ndi("one"))).isEqualTo(ImportResult.Done)
        val first = File(library.candidates().first())
        assertThat(first.isNamed("one")).isTrue()
        assertThat(first.canWrite() && !isRoot()).isFalse()
        assertThat(library.changes.value).isEqualTo(1)

        assertThat(import(ndi("two"))).isEqualTo(ImportResult.Done)
        val second = File(library.candidates().first())
        // A loaded library would be handed out again if it had the same name.
        assertThat(second.name).isNotEqualTo(first.name)
        assertThat(second.isNamed("two")).isTrue()
        assertThat(first.exists()).isFalse()
        assertThat(library.candidates()).containsExactly(second.path, "libndi.so").inOrder()
        assertThat(library.changes.value).isEqualTo(2)

        runBlocking { library.removeImported() }
        assertThat(library.hasImported()).isFalse()
        assertThat(library.changes.value).isEqualTo(3)
    }

    @Test fun `refuses anything else, and keeps what it has`() {
        import(ndi("good"))
        assertThat(import("PK zip".toByteArray())).isEqualTo(ImportResult.NotNdi)
        assertThat(import(ByteArray(0))).isEqualTo(ImportResult.NotNdi)
        assertThat(import(elf(0xB7, type = 2))).isEqualTo(ImportResult.NotNdi)  // A program.
        assertThat(import(elf(0xB7, text = "NDIlib_initial sqlite3_initialize"))).isEqualTo(ImportResult.NotNdi)
        assertThat(import(elf(0x28, bits = 32))).isEqualTo(ImportResult.WrongProcessor)
        assertThat(import(elf(0x3E))).isEqualTo(ImportResult.WrongProcessor)
        assertThat(import(object : InputStream() {
            override fun read(): Int = throw IOException("The stick has been pulled out")
        })).isEqualTo(ImportResult.Failed)
        assertThat(File(library.candidates().first()).isNamed("good")).isTrue()
        assertThat(library.changes.value).isEqualTo(1)
        assertThat(folder.list()).asList().hasSize(1)
    }

    @Test fun `survives whatever goes wrong in the app that has the file`() {
        val uri = Uri.parse("content://files/libndi.so")
        for (problem in listOf(SecurityException("No longer allowed"), IllegalArgumentException("Unknown document"), IllegalStateException(), FileNotFoundException())) {
            shadowOf(resolver).registerInputStreamSupplier(uri) { throw problem }
            assertThat(runBlocking { library.import(resolver, uri) }).isEqualTo(ImportResult.Failed)
        }
        shadowOf(resolver).registerInputStreamSupplier(uri) { null }
        assertThat(runBlocking { library.import(resolver, uri) }).isEqualTo(ImportResult.Failed)
        assertThat(library.hasImported()).isFalse()
        assertThat(import(ndi("good"))).isEqualTo(ImportResult.Done)
    }

    @Test fun `notices when the end is missing`() {
        val whole = ndi("whole")
        for (length in listOf(whole.size - 1, 100, 64, 63, 20)) assertThat(import(whole.copyOf(length))).isEqualTo(ImportResult.Incomplete)
        assertThat(library.hasImported()).isFalse()
        assertThat(NdiLibrary.lengthOf(whole)).isEqualTo(whole.size.toLong())
        assertThat(NdiLibrary.lengthOf(elf(0x28, bits = 32, text = "abc"))).isEqualTo(64L + 3 + 128)
    }

    @Test fun `does not copy a film to find out that it is one`() {
        var taken = 0
        assertThat(import(object : InputStream() {
            override fun read(): Int {
                check(++taken < 100_000) { "It is being copied" }
                return 0x47
            }
        })).isEqualTo(ImportResult.NotNdi)
    }

    @Test fun `several at once do not get in each other's way`() = runBlocking {
        val results = (0 until 8).map { i ->
            val uri = Uri.parse("content://files/$i")
            shadowOf(resolver).registerInputStream(uri, ByteArrayInputStream(elf(0xB7, text = "NDIlib_initialize" + "$i".repeat(300_000))))
            async(Dispatchers.Default) { library.import(resolver, uri) }
        }.awaitAll()
        assertThat(results.toSet()).containsExactly(ImportResult.Done)
        assertThat(folder.list()).asList().hasSize(1)
        val survivor = File(library.candidates().first()).readText().substringAfter("NDIlib_initialize").trimEnd('\u0000')
        assertThat(survivor.toSet()).hasSize(1)
        assertThat(survivor).hasLength(300_000)
    }

    @Test fun `knows processors`() {
        assertThat(NdiLibrary.processorOf(elf(0xB7))).isEqualTo("arm64-v8a")
        assertThat(NdiLibrary.processorOf(elf(0x28))).isEqualTo("armeabi-v7a")
        assertThat(NdiLibrary.processorOf(elf(0x3E))).isEqualTo("x86_64")
        assertThat(NdiLibrary.processorOf(elf(0x03))).isEqualTo("x86")
        assertThat(NdiLibrary.processorOf(elf(0xF3))).isEqualTo("unknown")
        assertThat(NdiLibrary.processorOf(elf(0xB7).copyOf(19))).isNull()
    }

    private fun isRoot() = System.getProperty("user.name") == "root"
}

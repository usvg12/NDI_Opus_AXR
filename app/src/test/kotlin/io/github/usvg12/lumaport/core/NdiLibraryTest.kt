package io.github.usvg12.lumaport.core

import android.app.Application
import android.net.Uri
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.core.NdiLibrary.ImportResult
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
import java.io.IOException
import java.io.InputStream

@RunWith(AndroidJUnit4::class)
@Config(sdk = [35], application = Application::class)
class NdiLibraryTest {
    @get:Rule val temporary = TemporaryFolder()
    private val folder get() = File(temporary.root, "ndi")
    private val library by lazy { NdiLibrary(folder) }
    private val resolver = ApplicationProvider.getApplicationContext<Application>().contentResolver

    private fun elf(machine: Int, type: Int = 3, text: String = "") =
        ByteArray(64).also { header ->
            byteArrayOf(0x7F, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte()).copyInto(header)
            header[16] = type.toByte()
            header[18] = machine.toByte()
        } + text.toByteArray()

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
        assertThat(import(elf(0xB7, text = "one"))).isEqualTo(ImportResult.Done)
        val first = File(library.candidates().first())
        assertThat(first.readText()).endsWith("one")
        assertThat(first.canWrite() && !isRoot()).isFalse()
        assertThat(library.changes.value).isEqualTo(1)

        assertThat(import(elf(0xB7, text = "two"))).isEqualTo(ImportResult.Done)
        val second = File(library.candidates().first())
        // A loaded library would be handed out again if it had the same name.
        assertThat(second.name).isNotEqualTo(first.name)
        assertThat(second.readText()).endsWith("two")
        assertThat(first.exists()).isFalse()
        assertThat(library.candidates()).containsExactly(second.path, "libndi.so").inOrder()
        assertThat(library.changes.value).isEqualTo(2)

        runBlocking { library.removeImported() }
        assertThat(library.hasImported()).isFalse()
        assertThat(library.changes.value).isEqualTo(3)
    }

    @Test fun `refuses anything else, and keeps what it has`() {
        import(elf(0xB7, text = "good"))
        assertThat(import("PK zip".toByteArray())).isEqualTo(ImportResult.NotALibrary)
        assertThat(import(ByteArray(0))).isEqualTo(ImportResult.NotALibrary)
        assertThat(import(elf(0xB7, type = 2))).isEqualTo(ImportResult.NotALibrary)  // A program.
        assertThat(import(elf(0x28))).isEqualTo(ImportResult.WrongProcessor)
        assertThat(import(elf(0x3E))).isEqualTo(ImportResult.WrongProcessor)
        assertThat(import(object : InputStream() {
            override fun read(): Int = throw IOException("The stick has been pulled out")
        })).isEqualTo(ImportResult.Failed)
        assertThat(File(library.candidates().first()).readText()).endsWith("good")
        assertThat(library.changes.value).isEqualTo(1)
        assertThat(folder.list()).asList().hasSize(1)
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

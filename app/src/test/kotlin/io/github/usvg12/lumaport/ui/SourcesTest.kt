package io.github.usvg12.lumaport.ui

import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.engine.NdiSource
import org.junit.Test

class SourcesTest {
    @Test fun `tells a source from its computer`() {
        fun parts(name: String) = NdiSource(name).let { it.host to it.channel }
        assertThat(parts("STUDIO (Camera 1)")).isEqualTo("STUDIO" to "Camera 1")
        assertThat(parts("STUDIO (Camera 1 (left))")).isEqualTo("STUDIO" to "Camera 1 (left)")
        assertThat(parts("iPhone (2) (Camera)")).isEqualTo("iPhone (2)" to "Camera")
        assertThat(parts("STUDIO (Camera :))")).isEqualTo("STUDIO" to "Camera :)")
        assertThat(parts("STUDIO (  Camera 1 )")).isEqualTo("STUDIO" to "Camera 1")
        for (name in listOf("Encoder", "Encoder(1)", "Encoder (1) HD", ")", " (1)", "")) assertThat(parts(name)).isEqualTo("" to name)
        // There must be something to read.
        assertThat(parts("STUDIO ()")).isEqualTo("STUDIO" to "STUDIO ()")
    }

    @Test fun `lists every source below its computer`() {
        val sources = listOf("studio (b)", "OB VAN (Rig)", "STUDIO (Camera 10)", "STUDIO (camera 1)", "Encoder", "Studio (A)").map { NdiSource(it) }
        val listed = sources.byHost()
        // Names that differ only in capitals are still two computers, and neither may hide the other.
        assertThat(listed.keys).containsExactly("", "OB VAN", "STUDIO", "Studio", "studio").inOrder()
        assertThat(listed.getValue("STUDIO").map { it.channel }).containsExactly("camera 1", "Camera 10").inOrder()
        assertThat(listed.values.flatten()).containsExactlyElementsIn(sources)
        assertThat(sources.reversed().byHost().toList()).isEqualTo(listed.toList())
    }
}

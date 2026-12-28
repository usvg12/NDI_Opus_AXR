package io.github.usvg12.lumaport.ui

import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.engine.NdiSource
import org.junit.Test

class SourcesTest {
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

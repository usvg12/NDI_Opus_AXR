package io.github.usvg12.lumaport.ui

import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.engine.Content
import io.github.usvg12.lumaport.engine.VideoInfo
import org.junit.Test

class DescribeTest {
    private fun video(fps: Double, interlaced: Boolean = false) = VideoInfo(
        width = 1920, height = 1080, fps = fps, interlaced = interlaced, pixel = "UYVY", sampling = "4:2:2", bits = 8, alpha = false, matrix = "BT.709",
        transfer = "SDR", primaries = "BT.709", hdr = false, declared = false, content = Content(), aspect = emptyList(),
    )

    @Test fun `frame rates are written the way the trade does`() {
        assertThat(video(60.0).summary()).isEqualTo("1920 × 1080p60")
        assertThat(video(100.0).summary()).isEqualTo("1920 × 1080p100")
        assertThat(video(60000 / 1001.0).summary()).isEqualTo("1920 × 1080p59.94")
        assertThat(video(24000 / 1001.0).summary()).isEqualTo("1920 × 1080p23.98")
        assertThat(video(12.5).summary()).isEqualTo("1920 × 1080p12.5")
        assertThat(video(25.0, interlaced = true).summary()).isEqualTo("1920 × 1080i25")
    }

    @Test fun `nothing is claimed about a source without a steady rate`() {
        assertThat(video(0.0).summary()).isEqualTo("1920 × 1080p")
    }
}

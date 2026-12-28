package io.github.usvg12.lumaport.ui

import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import io.github.usvg12.lumaport.engine.NetworkSettings
import org.junit.Test

class AddressTest {
    @Test fun `tells addresses from other text`() {
        for (good in listOf("192.168.1.20", " 10.0.0.1 ", "0.0.0.0", "255.255.255.255", "fe80::1", "fe80::1%wlan0", "2001:db8::ff00:42:8329", "::1", "studio-pc", "studio-pc.local", "a.b.example")) {
            assertWithMessage(good).that(isAddress(good)).isTrue()
        }
        for (bad in listOf("", " ", "192.168.1", "192.168.1.256", "192.168..1", "1.2.3.4.5", "1.2.3.4000", "two words", "a,b", "http://studio", "studio-", "-studio", "studio..local", ".", ":", "a:b", "x".repeat(254))) {
            assertWithMessage(bad).that(isAddress(bad)).isFalse()
        }
    }

    @Test fun `keeps each address once`() {
        val network = NetworkSettings(extraIps = "10.0.0.1, 10.0.0.2")
        assertThat(network.withAddress(" 10.0.0.3 ").extraIps).isEqualTo("10.0.0.1,10.0.0.2,10.0.0.3")
        assertThat(network.withAddress("10.0.0.2").extraIps).isEqualTo("10.0.0.1,10.0.0.2")
        assertThat(NetworkSettings().withAddress("studio-pc").extraIps).isEqualTo("studio-pc")
    }
}

package io.github.usvg12.lumaport

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.ui.App
import io.github.usvg12.lumaport.ui.LumaPortTheme

class MainActivity : ComponentActivity() {
    private val receiver get() = (application as LumaPortApp).receiver

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (savedInstanceState == null) open(intent)
        setContent { LumaPortTheme { App(receiver) } }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        open(intent)
    }

    override fun onStart() {
        super.onStart()
        receiver.setVisible(true)
    }

    override fun onStop() {
        receiver.setVisible(false)
        super.onStop()
    }

    /** For automation: `adb shell am start -n io.github.usvg12.lumaport/.MainActivity --es source "STUDIO (Camera 1)"`. */
    private fun open(intent: Intent) {
        val name = intent.getStringExtra(EXTRA_SOURCE)?.takeIf { it.isNotBlank() } ?: return
        receiver.stage.open(NdiSource(name, intent.getStringExtra(EXTRA_ADDRESS).orEmpty()))
    }

    companion object {
        const val EXTRA_SOURCE = "source"
        const val EXTRA_ADDRESS = "address"
    }
}

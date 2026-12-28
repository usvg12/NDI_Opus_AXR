package io.github.usvg12.lumaport

import android.app.Application
import io.github.usvg12.lumaport.core.Receiver

class LumaPortApp : Application() {
    val receiver by lazy { Receiver(this) }
}

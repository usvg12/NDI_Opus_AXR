package io.github.usvg12.lumaport

import java.io.File
import kotlin.concurrent.thread

private object FakeNdiBridge {
    init {
        System.load(System.getProperty("lp.fakeNdi")!!)
    }

    external fun tell(library: ByteArray, command: ByteArray): String
}

/** What happens on the network, as far as the app can tell. [library] is the one that the app has loaded. */
class FakeNdi(private val library: File) {
    @Volatile private var sending = false
    private var sender: Thread? = null

    private fun tell(command: String): String = FakeNdiBridge.tell(library.path.encodeToByteArray(), command.encodeToByteArray())
    private fun order(command: String) = tell(command).let { check(it.isEmpty()) { "$command: $it" } }

    /** These are the sources on the network now. */
    fun offer(vararg names: String) = order("sources ${names.joinToString("|")}")

    /** Whichever source the app looks at, it answers and sends a grey picture and sound from now on. */
    fun startSending(width: Int = 1920, height: Int = 1080, camera: Boolean = false) {
        order("ptz ${if (camera) 1 else 0}")
        order("connected 1")
        sending = true
        sender = thread(name = "fake sender") {
            while (sending) {
                order("video $width $height")
                order("audio 48000 2 800")
                Thread.sleep(16)
            }
        }
    }

    /** The source is gone, or the network. */
    fun stopSending() {
        if (sender == null) return
        sending = false
        sender?.join()
        sender = null
        order("connected 0")
    }

    /** The source has a web page for its settings. */
    fun offerWebPage(address: String) = order("web $address")

    fun sendMetadata(xml: String) = order("metadata $xml")

    /** What the camera has been told, oldest first. */
    val cameraCommands: List<String> get() = tell("ptzLog").lines().filter { it.isNotEmpty() }

    /** How often the app has begun to look for sources, and whether it is doing so. */
    val searches: Int get() = tell("count allFinders").toInt()
    val searching: Boolean get() = tell("count finders") != "0"

    /** How many connections the app has begun, and how many it has. */
    val connections: Int get() = tell("count allReceivers").toInt()
    val connected: Int get() = tell("count receivers").toInt()

    /** Everything about how the app has used NDI that is not allowed. */
    val misuse: List<String> get() = tell("misuse").lines().filter { it.isNotEmpty() }
}

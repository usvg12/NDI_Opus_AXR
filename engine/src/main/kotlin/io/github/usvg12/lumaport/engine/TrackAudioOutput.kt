package io.github.usvg12.lumaport.engine

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTimestamp
import android.media.AudioTrack
import android.os.Process
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.concurrent.thread

/**
 * Plays a viewer's sound through an [AudioTrack], the kind of output that Android XR can give a place in the
 * room. [Viewer.setDirectAudio] is the alternative: less delay, but no place.
 *
 * The output buffer starts as small as the system allows and grows only if the sound breaks up.
 */
class TrackAudioOutput(private val viewer: Viewer, private val sampleRate: Int) : AutoCloseable {
    @Volatile private var running = true
    @Volatile private var renew = false
    private var track: AudioTrack? = null  // This and the next two: guarded by `this`.
    private var placement: ((AudioTrack) -> Unit)? = null
    private var framesWritten = 0L

    private val thread = thread(name = "lp-track", isDaemon = true) {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
        while (running) {
            try {
                play()
            } catch (e: RuntimeException) {
                // The audio system restarts now and then, and may refuse a track while it does.
                Log.w(TAG, "Audio output failed, trying again", e)
                if (running) Thread.sleep(RETRY_MS)
            }
        }
    }

    /**
     * Decides where the sound comes from; null leaves that to the system. [place] is called for the current track
     * and for any that replaces it, not necessarily on this thread.
     */
    @Synchronized fun setPlacement(place: ((AudioTrack) -> Unit)?) {
        if (place == null && placement != null) renew = true  // A track cannot be un-placed.
        placement = place
        track?.let { place?.invoke(it) }
    }

    /** Milliseconds from handing over a sample until it is heard, or negative if that is not known. */
    val latencyMs: Double
        @Synchronized get() {
            val stamp = AudioTimestamp()
            if (track?.getTimestamp(stamp) != true || stamp.nanoTime == 0L) return -1.0
            val ahead = (framesWritten - stamp.framePosition) * 1000.0 / sampleRate
            return maxOf(0.0, ahead - (System.nanoTime() - stamp.nanoTime) / 1e6)
        }

    val underruns: Int @Synchronized get() = track?.underrunCount ?: 0

    private fun play() {
        val track = createTrack()
        try {
            val chunk = sampleRate / 200  // 5 ms.
            val buffer = ByteBuffer.allocateDirect(chunk * FRAME_BYTES).order(ByteOrder.nativeOrder())
            track.setBufferSizeInFrames(2 * chunk)
            renew = false
            synchronized(this) {
                this.track = track
                framesWritten = 0
                placement?.invoke(track)
            }
            track.play()
            var knownUnderruns = 0
            while (running && !renew) {
                if (!viewer.renderAudio(buffer, chunk)) {
                    running = false  // The viewer is gone.
                    return
                }
                buffer.clear()
                val written = track.write(buffer, buffer.capacity(), AudioTrack.WRITE_BLOCKING)
                check(written >= 0) { "AudioTrack.write returned $written" }
                synchronized(this) { framesWritten += written / FRAME_BYTES }
                val underruns = track.underrunCount
                if (underruns > knownUnderruns) {
                    knownUnderruns = underruns
                    track.setBufferSizeInFrames(track.bufferSizeInFrames + chunk)
                }
            }
        } finally {
            synchronized(this) { this.track = null }
            track.release()
        }
    }

    private fun createTrack(): AudioTrack {
        val format = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
            .setSampleRate(sampleRate)
            .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
            .build()
        // Media with these attributes is rendered as a pair of speakers either side of where it is placed.
        val attributes = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
            .build()
        val minimum = AudioTrack.getMinBufferSize(sampleRate, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_FLOAT)
        return AudioTrack.Builder()
            .setAudioFormat(format)
            .setAudioAttributes(attributes)
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setBufferSizeInBytes(maxOf(2 * minimum, sampleRate / 10 * FRAME_BYTES))  // Room to grow, not what is used.
            .build()
    }

    /** Falls silent before it returns. */
    override fun close() {
        running = false
        thread.join()
    }

    private companion object {
        const val TAG = "TrackAudioOutput"
        const val FRAME_BYTES = 2 * Float.SIZE_BYTES
        const val RETRY_MS = 300L
    }
}

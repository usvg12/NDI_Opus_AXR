#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/video/stream_source.h"

namespace lp {

/// Which of the source's channels to listen to.
struct ChannelSelection {
    enum class Mode : uint8_t {
        Auto,  ///< Stereo as is; 5.1 folded down; otherwise the first two channels.
        Pair,  ///< Channels `first` and `first + 1`.
        Sum,   ///< Everything, mixed to both ears.
    };
    Mode mode = Mode::Auto;
    int first = 0;
};

/// What a sample value of 1.0 means. NDI defines it as the professional reference level (+4 dBu) with 20 dB of
/// headroom above, but computer sources put full scale there instead.
enum class LevelReference : uint8_t {
    Auto,       ///< Full scale, until the source proves it uses the headroom.
    FullScale,  ///< 1.0 is as loud as it gets.
    Smpte,      ///< 1.0 is -20 dBFS.
    Ebu,        ///< 1.0 is -18 dBFS.
};

/// Turns a network audio stream into a steady one for the output device.
///
/// The sender's audio clock and ours never quite agree, and packets arrive in lumps. What matters for both
/// latency and reliability is how close the buffer comes to running dry, so twice a second this notes the
/// emptiest it has been and
///   - estimates from that both the true level and the difference between the two clocks (an alpha-beta filter),
///   - tracks how far below the usual level late packets push it, which sets the safety margin, and
///   - resamples very slightly faster or slower to keep the emptiest moment at that margin.
///
/// push() and render() may each be called from one thread. render() is real-time safe: it never locks,
/// allocates, or waits.
class AudioPipeline {
public:
    static constexpr int kOutputChannels = 2;

    explicit AudioPipeline(int outputSampleRate);
    ~AudioPipeline();
    AudioPipeline(const AudioPipeline&) = delete;
    AudioPipeline& operator=(const AudioPipeline&) = delete;

    int outputRate() const { return outputRate_; }

    void push(const AudioBlock& block);

    /// Fills `frames` interleaved stereo frames, with silence where there is nothing to play.
    void render(float* out, int frames);

    /// Forgets the sound that has piled up while nobody was calling render(), but nothing that has been learned
    /// about the network. For the thread that calls render().
    void dropBacklog();

    /// Drops buffered audio, for example when the source changes. Callable from any thread.
    void flush() {
        loudnessReset_.store(true, std::memory_order_release);
        flushRequested_.store(true, std::memory_order_release);
    }

    void setVolume(float volume) { volume_.store(volume, std::memory_order_relaxed); }
    void setMuted(bool muted) { muted_.store(muted, std::memory_order_relaxed); }
    void setChannels(ChannelSelection selection);
    void setLevelReference(LevelReference reference) { reference_.store(reference, std::memory_order_relaxed); }
    /// Extra delay, to line sound up with video that is being held back.
    void setExtraDelayMs(double ms) { extraDelayMs_.store(static_cast<float>(ms), std::memory_order_relaxed); }

    struct Settings {
        float volume;
        bool muted;
        ChannelSelection channels;
        LevelReference reference;
    };
    Settings settings() const;

    struct Stats {
        bool playing = false;
        int sampleRate = 0;
        int channels = 0;
        int64_t underruns = 0;
        double bufferedMs = 0;     ///< Typical amount waiting to be played.
        double marginMs = 0;       ///< Safety margin currently in force.
        double correctionPpm = 0;  ///< How far from nominal speed playback is running.
        float peakLeft = 0;        ///< Since the last call to stats().
        float peakRight = 0;
        bool headroomDetected = false;  ///< Auto level reference has settled on professional level.
    };
    Stats stats();

private:
    class Ring;
    struct Converter;  // Resampling filter for one input rate.

    void mixDown(const AudioBlock& block, float* out) const;
    void adoptPending();
    void restart();
    bool advanceBuffering(int frames);
    void renderChunk(float* out, int frames);
    void trackLevel(int frames);
    void endOfWindow();
    void observeJitter(double dipMs);
    double marginMs() const;
    void resample(double position, double step, float* out, int frames);
    void applyGain(float* out, int frames);
    double step() const;
    double availableFrames() const;
    double targetMs() const;

    const int outputRate_;
    const std::unique_ptr<Ring> ring_;

    // Hand-over of a new filter from push() to render(). `pending_` is owned by whoever swaps it out; `retired_`
    // carries the old one back so that it is freed off the real-time thread.
    std::atomic<Converter*> pending_{nullptr};
    std::atomic<Converter*> retired_{nullptr};

    // push() only.
    int inputRate_ = 0;
    std::vector<float> mixBuffer_;
    int loudBlocks_ = 0;

    // render() only.
    Converter* active_ = nullptr;
    bool playing_ = false;
    double position_ = 0;          ///< Fractional read position, in input frames past the ring's read index.
    double correction_ = 0;        ///< Relative speed change now in effect.
    double correctionTarget_ = 0;
    double pendingSkip_ = 0;       ///< Input frames to jump over, cross-fading, in the next chunk.

    // Measurements over the current window.
    double windowMinFrames_ = 0;
    double windowSumFrames_ = 0;
    int windowElapsed_ = 0;        ///< In output frames.

    // Estimates carried from window to window.
    bool levelKnown_ = false;
    double levelMs_ = 0;           ///< How full the buffer usually is at its emptiest.
    double drift_ = 0;             ///< How much faster the sender's clock runs than ours.
    int shifts_ = 0;               ///< Consecutive windows that disagreed wildly with the estimate.
    double jitterMs_ = 0;          ///< How far below levelMs_ the buffer has recently dipped.
    double calmSeconds_ = 0;       ///< Since jitter last mattered.

    int startDelay_ = -1;          ///< Output frames to wait before playing; -1 until data arrives.
    int64_t gapFrames_ = -1;       ///< Output frames since playback ran dry; -1 if it has not.
    float gain_ = 0;
    float limiterGain_ = 1;
    int fadeInRemaining_ = 0;
    std::vector<float> scratch_;   ///< Contiguous copy of the input a chunk needs.
    std::vector<float> fadeBuffer_;

    // Settings and statistics.
    std::atomic<float> volume_{1};
    std::atomic<bool> muted_{false};
    std::atomic<uint32_t> channels_{0};
    std::atomic<LevelReference> reference_{LevelReference::Auto};
    std::atomic<float> extraDelayMs_{0};
    std::atomic<bool> flushRequested_{false};
    std::atomic<bool> loudnessReset_{false};
    std::atomic<bool> headroomDetected_{false};
    std::atomic<int> statRate_{0};
    std::atomic<int> statChannels_{0};
    std::atomic<bool> statPlaying_{false};
    std::atomic<int64_t> statUnderruns_{0};
    std::atomic<float> statBufferedMs_{0};
    std::atomic<float> statMarginMs_{0};
    std::atomic<float> statPpm_{0};
    std::atomic<float> peakLeft_{0};
    std::atomic<float> peakRight_{0};
};

}  // namespace lp

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/audio/audio_pipeline.h"
#include "core/base/stats.h"
#include "core/base/worker.h"
#include "core/engine/reception_monitor.h"
#include "core/ndi/finder.h"
#include "core/ndi/ndi_runtime.h"
#include "core/video/frame_pacer.h"
#include "core/video/frame_rate_check.h"
#include "core/video/frame_sink.h"
#include "core/video/stereo_detector.h"
#include "core/video/stream_source.h"

namespace lp {

struct PlaybackOptions {
    enum class Precision : uint8_t {
        Auto = 0,     ///< Best, until this device proves unable to keep up.
        Best = 1,     ///< 16-bit where the source allows it.
        Fastest = 2,  ///< 8-bit.
    };
    Precision precision = Precision::Auto;
    bool preview = false;       ///< Ask for the low-bandwidth stream.
    bool audio = true;
    bool smooth = false;        ///< Even out arrival jitter, at the price of a little delay.
    double audioDelayMs = 0;    ///< Added by the viewer to line sound up with the picture.
    bool tallyProgram = false;  ///< What to tell the source about how it is being used.
    bool tallyPreview = false;
    bool operator==(const PlaybackOptions&) const = default;
};

enum class PlayerState : uint8_t {
    Idle,          ///< Nothing has been asked for.
    Connecting,
    Live,
    Stalled,       ///< Connected, but nothing has arrived for a while.
    Reconnecting,  ///< The source went away. It is picked up again as soon as it returns.
    Paused,        ///< Suspended while nobody is looking.
    Failed,        ///< Cannot work until something changes, such as the NDI runtime being installed.
};
const char* toString(PlayerState state);

struct PlayerInfo {
    PlayerState state = PlayerState::Idle;
    NdiSource source;
    std::string error;

    bool hasVideo = false;
    VideoFormat format;
    ColorDescription color;
    bool colorFromMetadata = false;
    FrameRate rate;  ///< 0 if the source does not keep to any.
    float pictureAspect = 0;
    ContentGuess content;

    int audioRate = 0;
    int audioChannels = 0;

    bool onProgram = false;  ///< The source says it is on air somewhere.
    bool onPreview = false;
    bool ptz = false;
    std::string webControlUrl;

    ReceptionMonitor::Verdict reception = ReceptionMonitor::Verdict::Good;
    bool reducedPrecision = false;  ///< Precision::Auto has settled for 8 bits.
    int reconnects = 0;
};

struct PlayerStats {
    double receivedPerSecond = 0;
    SampleWindow::Summary arrivalJitterMs;  ///< How unevenly frames arrive.
    double pacingDelayMs = 0;               ///< Delay added in smooth mode.
    int64_t received = 0;
    int64_t dropped = 0;
    int queued = 0;
    double lossRatio = 0;
    int64_t rejected = 0;
    double uptimeSeconds = 0;  ///< Since the current connection went live.
};

/// Keeps one source playing: connects, watches over the connection, and reconnects for as long as the source is
/// wanted.
///
/// One control thread creates, supervises and destroys the stream; every public method only leaves it a note.
/// Frames and sound go straight from the receiving threads to the renderer and the audio pipeline.
class Player final : private StreamListener {
public:
    struct Host {
        std::function<std::shared_ptr<NdiRuntime>()> runtime;              ///< Null while none is loaded.
        std::function<std::string(const std::string& name)> locate;        ///< A source's current address, or "".
        std::function<void()> changed;                                     ///< info() has changed. Any thread.
        std::string receiverName = "LumaPort";
        std::string productVersion = "1.0";
        std::function<std::string()> discoveryServers;
        /// How long a source may be gone before it is given a completely new receiver, the first time. The
        /// interval doubles from there, up to a minute.
        int64_t renewAfterNs = 10'000'000'000;
    };

    /// `video` and `audio` must outlive the player.
    Player(Host host, FrameSink& video, AudioPipeline& audio);
    ~Player() override;

    void open(const NdiSource& source);
    void close();
    void setOptions(const PlaybackOptions& options);
    /// Lets go of the source while nobody is looking, keeping it in mind, and picks it up again later.
    void setActive(bool active);
    /// The same, but for the engine while there is no runtime to use. The built-in patterns do not need one and
    /// go on regardless.
    void hold();
    void release();
    /// Waits until everything asked for so far has been done.
    void settle();
    void sendPtz(const PtzCommand& command);
    /// Something outside has changed for the better (the runtime was loaded, the network is back): try now.
    void retry();

    PlayerInfo info() const;
    PlayerStats stats() const;
    PlaybackOptions options() const;

private:
    // StreamListener; each on its own thread.
    void onVideoFrame(VideoFrame frame) override;
    void onAudioBlock(const AudioBlock& block) override;
    void onMetadata(std::string_view xml) override;

    struct Steering {
        PtzCommand command;
        uint64_t openTicket;  ///< Tells which camera it was meant for.
    };

    void run();
    void steer(const std::vector<Steering>& commands);
    void startStream(bool sameSource);
    void stopStream();
    void supervise();
    void forgetTally();
    template <class Change>
    void update(Change&& change);
    void setState(PlayerState state, std::string error = {});

    struct Wanted {
        /// Playing has to wait for the runtime.
        bool mustWait() const;

        NdiSource source;
        bool open = false;
        bool active = true;
        bool held = false;
        PlaybackOptions options;
        uint64_t openTicket = 0;   ///< Goes up with every open() and close().
        bool operator==(const Wanted&) const = default;
    };

    const Host host_;
    FrameSink& video_;
    AudioPipeline& audio_;

    mutable std::mutex mutex_;  // Guards this group.
    std::condition_variable wake_;
    std::condition_variable settled_;
    Wanted wanted_;
    uint64_t requests_ = 0, handled_ = 0;
    std::vector<Steering> steering_;
    bool retry_ = false;      ///< Someone has reason to believe that trying again will help.
    bool attention_ = false;  ///< Something happened that the control thread should look at now.
    PlayerInfo info_;
    PlayerStats counters_;

    // Control thread only.
    Wanted applied_;
    std::unique_ptr<StreamSource> stream_;
    std::vector<PtzCommand> moving_;  ///< What keeps the camera moving at the moment.
    std::string activeUrl_;
    int64_t openedNs_ = 0;
    int64_t lostNs_ = 0;       ///< When the connection was last seen to be gone, or 0.
    int64_t renewAfterNs_ = 0;
    int64_t retryAtNs_ = 0;
    bool wasLive_ = false;
    bool wasConnected_ = false;  ///< When the runtime was last asked.
    bool reducedPrecision_ = false;
    ReceptionMonitor monitor_;

    // Written by the receiving threads.
    std::atomic<int64_t> firstVideoNs_{0};
    std::atomic<int64_t> lastVideoNs_{0};
    std::atomic<int64_t> lastAudioNs_{0};
    std::atomic<bool> smooth_{false};
    std::atomic<float> pacingDelayMs_{0};
    RateMeter videoRate_;
    SampleWindow arrivalJitter_;

    // Video thread only (and the control thread while there is no video thread).
    FramePacer pacer_;
    FrameRateCheck rateCheck_;
    StereoDetector detector_;
    int64_t lastThumbnailNs_ = 0;
    int64_t previousArrivalNs_ = 0;

    // Audio thread only, likewise.
    int audioRate_ = 0, audioChannels_ = 0;

    Worker worker_;
};

}  // namespace lp

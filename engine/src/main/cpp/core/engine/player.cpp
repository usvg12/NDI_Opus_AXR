#include "core/engine/player.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "core/base/clock.h"
#include "core/base/log.h"
#include "core/ndi/ndi_receiver.h"
#include "core/ndi/xml_scan.h"
#include "core/video/test_pattern.h"

namespace lp {
namespace {
constexpr const char* kTag = "Player";
constexpr auto kTick = std::chrono::milliseconds(200);
constexpr int64_t kQuietNs = 2 * kNsPerSec;           // Longer than any normal gap between frames.
constexpr int64_t kLostGraceNs = 700 * kNsPerMs;      // Brief dips in the connection count are not a loss.
constexpr int64_t kMovedGraceNs = 1500 * kNsPerMs;    // How long to let the runtime find a moved source itself.
constexpr int64_t kThumbnailEveryNs = 220 * kNsPerMs;  // The stereo detector wants four or five a second.
constexpr int64_t kRetryNs = 2 * kNsPerSec;
constexpr int64_t kMaxRenewNs = 60 * kNsPerSec;
}  // namespace

const char* toString(PlayerState state) {
    switch (state) {
        case PlayerState::Idle: return "idle";
        case PlayerState::Connecting: return "connecting";
        case PlayerState::Live: return "live";
        case PlayerState::Stalled: return "stalled";
        case PlayerState::Reconnecting: return "reconnecting";
        case PlayerState::Paused: return "paused";
        case PlayerState::Failed: return "failed";
    }
    return "?";
}

/// Applies `change` to the published information and, if it returns true, tells whoever is interested.
template <class Change>
void Player::update(Change&& change) {
    bool changed;
    {
        std::lock_guard lock(mutex_);
        changed = change(info_);
    }
    if (changed && host_.changed) host_.changed();
}

Player::Player(Host host, FrameSink& video, AudioPipeline& audio) : host_(std::move(host)), video_(video), audio_(audio) {
    worker_.start("lp-player", ThreadRole::Normal, [this] { run(); });
}

Player::~Player() {
    worker_.requestStop();
    {
        std::lock_guard lock(mutex_);
    }
    wake_.notify_all();
    worker_.stop();
}

// ---------------------------------------------------------------------------------------------------------
// Notes for the control thread

void Player::open(const NdiSource& source) {
    std::lock_guard lock(mutex_);
    wanted_.source = source;
    wanted_.open = true;
    ++wanted_.openTicket;
    ++requests_;
    wake_.notify_all();
}

void Player::close() {
    std::lock_guard lock(mutex_);
    wanted_.source = {};
    wanted_.open = false;
    ++wanted_.openTicket;
    ++requests_;
    wake_.notify_all();
}

void Player::setOptions(const PlaybackOptions& options) {
    std::lock_guard lock(mutex_);
    if (wanted_.options == options) return;
    wanted_.options = options;
    ++requests_;
    wake_.notify_all();
}

void Player::setActive(bool active) {
    std::lock_guard lock(mutex_);
    if (wanted_.active == active) return;
    wanted_.active = active;
    ++requests_;
    wake_.notify_all();
}

void Player::hold() {
    std::lock_guard lock(mutex_);
    wanted_.held = true;
    ++requests_;
    wake_.notify_all();
}

void Player::release() {
    std::lock_guard lock(mutex_);
    wanted_.held = false;
    ++requests_;
    wake_.notify_all();
}

void Player::settle() {
    std::unique_lock lock(mutex_);
    const uint64_t request = requests_;
    // Closing a connection takes a moment, but never this long.
    settled_.wait_for(lock, std::chrono::seconds(5), [&] { return handled_ >= request || worker_.stopping(); });
}

bool Player::Wanted::mustWait() const { return held && !testPatternFromUrl(source.url); }

void Player::sendPtz(const PtzCommand& command) {
    std::lock_guard lock(mutex_);
    const uint64_t ticket = wanted_.openTicket;
    // Speeds supersede one another: if the control thread is busy, only the last one matters.
    if (command.isSpeed()) {
        std::erase_if(steering_, [&](const Steering& s) { return s.command.kind == command.kind && s.openTicket == ticket; });
    }
    steering_.push_back({command, ticket});
    wake_.notify_all();
}

void Player::retry() {
    std::lock_guard lock(mutex_);
    retry_ = true;
    wake_.notify_all();
}

PlayerInfo Player::info() const {
    std::lock_guard lock(mutex_);
    return info_;
}

PlaybackOptions Player::options() const {
    std::lock_guard lock(mutex_);
    return wanted_.options;
}

PlayerStats Player::stats() const {
    PlayerStats s;
    {
        std::lock_guard lock(mutex_);
        s = counters_;
        if (info_.state != PlayerState::Live) s.uptimeSeconds = 0;
    }
    s.receivedPerSecond = videoRate_.perSecond(nowNs());
    s.arrivalJitterMs = arrivalJitter_.summarize();
    // The pacer works out its delay all the time, but only smooth mode makes anybody wait.
    if (smooth_.load(std::memory_order_relaxed)) s.pacingDelayMs = static_cast<double>(pacingDelayMs_.load(std::memory_order_relaxed));
    return s;
}

void Player::setState(PlayerState state, std::string error) {
    update([&](PlayerInfo& info) {
        if (info.state == state && info.error == error) return false;
        LP_LOGI(kTag, "%s -> %s %s", toString(info.state), toString(state), error.c_str());
        info.state = state;
        info.error = std::move(error);
        return true;
    });
}

// ---------------------------------------------------------------------------------------------------------
// The control thread

void Player::run() {
    while (!worker_.stopping()) {
        Wanted next;
        std::vector<Steering> steering;
        uint64_t request;
        bool retry;
        {
            std::unique_lock lock(mutex_);
            const auto called = [&] { return worker_.stopping() || requests_ != handled_ || retry_ || attention_ || !steering_.empty(); };
            if (stream_ || retryAtNs_ != 0) wake_.wait_for(lock, kTick, called);
            else wake_.wait(lock, called);  // Nothing to supervise.
            if (worker_.stopping()) break;
            next = wanted_;
            request = requests_;
            steering.swap(steering_);
            retry = std::exchange(retry_, false);
            attention_ = false;
        }

        steer(steering);  // While the camera that some of it may be meant for is still there.
        if (!(next == applied_)) {
            const Wanted before = std::exchange(applied_, next);
            const PlaybackOptions &was = before.options, &now = next.options;
            const bool sameSource = before.openTicket == next.openTicket;
            // Everything else can be changed without touching the connection.
            const bool restart = !sameSource || before.active != next.active || before.mustWait() != next.mustWait() || was.precision != now.precision ||
                                 was.preview != now.preview || was.audio != now.audio;
            smooth_.store(now.smooth, std::memory_order_relaxed);
            if (was.precision != now.precision) reducedPrecision_ = false;
            if (restart) startStream(sameSource);
            if (!sameSource) steer(steering);
            if (!restart && stream_ && (was.tallyProgram != now.tallyProgram || was.tallyPreview != now.tallyPreview)) {
                stream_->setTally(now.tallyProgram, now.tallyPreview);
            }
        } else if (retry && applied_.open && applied_.active && !applied_.mustWait() && (!stream_ || lostNs_ != 0)) {
            startStream(true);
        }
        supervise();

        std::lock_guard lock(mutex_);
        handled_ = std::max(handled_, request);
        settled_.notify_all();
    }
    stopStream();
    std::lock_guard lock(mutex_);
    settled_.notify_all();
}

void Player::steer(const std::vector<Steering>& commands) {
    for (const auto& [command, ticket] : commands) {
        if (!stream_ || ticket != applied_.openTicket) continue;
        stream_->sendPtz(command);
        if (!command.isSpeed()) continue;
        std::erase_if(moving_, [&](const PtzCommand& c) { return c.kind == command.kind; });
        if (command.x != 0 || command.y != 0) moving_.push_back(command);
    }
}

void Player::stopStream() {
    if (stream_) {
        // A camera does not stop by itself, and from now on nobody is at the controls.
        for (const PtzCommand& c : moving_) stream_->sendPtz({c.kind, 0, 0, 0});
    }
    moving_.clear();
    stream_.reset();  // No callback runs after this.
    monitor_.reset();
    pacer_.reset();
    rateCheck_.interrupt();
    videoRate_.clear();
    arrivalJitter_.clear();
    pacingDelayMs_.store(0, std::memory_order_relaxed);
    firstVideoNs_ = lastVideoNs_ = lastAudioNs_ = 0;
    previousArrivalNs_ = 0;
    lastThumbnailNs_ = 0;
    audioRate_ = audioChannels_ = 0;
    lostNs_ = 0;
    retryAtNs_ = 0;
    wasConnected_ = false;
    forgetTally();
}

/// Senders tell everyone who connects whether they are on air, except those that have only just been started. So what
/// they have said ends with the connection.
void Player::forgetTally() {
    update([](PlayerInfo& info) {
        const bool changed = info.onProgram || info.onPreview;
        info.onProgram = info.onPreview = false;
        return changed;
    });
}

void Player::startStream(bool sameSource) {
    stopStream();
    openedNs_ = nowNs();
    if (!sameSource || !applied_.open) {
        // A different source: forget everything about the last one, including its picture.
        video_.clear();
        audio_.flush();
        wasLive_ = false;
        reducedPrecision_ = false;
        renewAfterNs_ = host_.renewAfterNs;
        rateCheck_.reset();
        detector_.reset(applied_.source.name);
        update([&](PlayerInfo& info) {
            const PlayerState state = info.state;
            info = {};
            info.state = state;
            info.source = applied_.source;
            info.content = detector_.guess();
            return true;
        });
    }
    if (!applied_.open) return setState(PlayerState::Idle);
    if (!applied_.active || applied_.mustWait()) {
        // A frame that is still waiting to be shown keeps its receiver, and so the connection, alive.
        video_.releasePending();
        return setState(applied_.active ? PlayerState::Connecting : PlayerState::Paused);
    }

    StreamListener& self = *this;
    const NdiSource& source = applied_.source;
    activeUrl_ = source.url;
    if (const auto pattern = testPatternFromUrl(source.url)) {
        stream_ = std::make_unique<TestPatternSource>(*pattern, self);
    } else {
        const std::shared_ptr<NdiRuntime> runtime = host_.runtime ? host_.runtime() : nullptr;
        if (!runtime) return setState(PlayerState::Failed, "runtime");
        // The address the finder has now is fresher than the one the viewer picked from a list.
        const std::string located = host_.locate ? host_.locate(source.name) : "";
        if (!located.empty()) activeUrl_ = located;
        const PlaybackOptions& o = applied_.options;
        NdiReceiver::Options options;
        options.source = {source.name, activeUrl_};
        const bool fast = o.precision == PlaybackOptions::Precision::Fastest || (o.precision == PlaybackOptions::Precision::Auto && reducedPrecision_);
        options.precision = fast ? NdiReceiver::Precision::Fastest : NdiReceiver::Precision::Best;
        options.bandwidth = o.preview ? NdiReceiver::Bandwidth::Preview : NdiReceiver::Bandwidth::Full;
        options.audio = o.audio;
        options.receiverName = host_.receiverName;
        options.productVersion = host_.productVersion;
        if (host_.discoveryServers) options.discoveryServers = host_.discoveryServers();
        stream_ = NdiReceiver::create(runtime, options, self);
        if (!stream_) {
            retryAtNs_ = nowNs() + kRetryNs;
            return setState(PlayerState::Failed, "receiver");
        }
    }
    if (!applied_.options.audio) audio_.flush();
    stream_->setTally(applied_.options.tallyProgram, applied_.options.tallyPreview);
    setState(wasLive_ ? PlayerState::Reconnecting : PlayerState::Connecting);
}

void Player::supervise() {
    const int64_t now = nowNs();
    if (!stream_) {
        if (retryAtNs_ != 0 && now >= retryAtNs_) startStream(true);
        return;
    }
    const StreamHealth health = stream_->health();
    const int64_t lastVideo = lastVideoNs_, lastAudio = lastAudioNs_, firstVideo = firstVideoNs_;
    const int64_t lastAny = std::max(lastVideo, lastAudio);
    const bool flowing = lastAny != 0 && now - lastAny < kQuietNs;

    if (std::exchange(wasConnected_, health.connected) && !health.connected) forgetTally();
    // Frames are the best proof of a connection; the runtime's count of them can lag.
    if (health.connected || flowing) lostNs_ = 0;
    else if (lostNs_ == 0) lostNs_ = now;

    if (flowing) {
        wasLive_ = true;
        renewAfterNs_ = host_.renewAfterNs;
        setState(PlayerState::Live);
    } else if (lostNs_ == 0) {
        setState(lastAny != 0 || now - openedNs_ > 2 * kQuietNs ? PlayerState::Stalled : PlayerState::Connecting);
    } else if (now - lostNs_ > kLostGraceNs || lastAny == 0) {
        setState(wasLive_ ? PlayerState::Reconnecting : PlayerState::Connecting);
        // The runtime looks for the source by itself. Help it when we know better, and start afresh now and
        // then in case it has got stuck.
        const std::string located = host_.locate ? host_.locate(applied_.source.name) : "";
        const bool moved = !located.empty() && located != activeUrl_ && now - lostNs_ > kMovedGraceNs;
        if (moved || now - lostNs_ > renewAfterNs_) {
            LP_LOGI(kTag, "Starting a new receiver (%s)", moved ? "the source moved" : "no answer");
            if (!moved) renewAfterNs_ = std::min(renewAfterNs_ * 2, kMaxRenewNs);
            update([](PlayerInfo& info) {
                ++info.reconnects;
                return true;
            });
            startStream(true);
            return;
        }
    }

    auto verdict = ReceptionMonitor::Verdict::Good;
    if (firstVideo != 0) verdict = monitor_.add(now, health.videoFrames, health.videoDropped, health.videoQueue);
    update([&](PlayerInfo& info) {
        const bool changed = info.ptz != health.ptzSupported || info.webControlUrl != health.webControlUrl ||
                             info.reception != verdict || info.reducedPrecision != reducedPrecision_;
        info.ptz = health.ptzSupported;
        info.webControlUrl = health.webControlUrl;
        info.reception = verdict;
        info.reducedPrecision = reducedPrecision_;
        counters_.received = health.videoFrames;
        counters_.dropped = health.videoDropped;
        counters_.queued = health.videoQueue;
        counters_.rejected = health.rejectedFrames;
        counters_.lossRatio = monitor_.lossRatio();
        counters_.uptimeSeconds = firstVideo != 0 ? static_cast<double>(now - firstVideo) / 1e9 : 0;
        return changed;
    });
    if (verdict == ReceptionMonitor::Verdict::SlowDevice && applied_.options.precision == PlaybackOptions::Precision::Auto &&
        !reducedPrecision_ && !testPatternFromUrl(applied_.source.url)) {
        LP_LOGW(kTag, "This device cannot keep up at full precision; switching to 8 bits");
        reducedPrecision_ = true;
        startStream(true);
        return;
    }

    // In smooth mode the picture is held back, so hold the sound back too.
    const double pacing = applied_.options.smooth ? static_cast<double>(pacingDelayMs_.load(std::memory_order_relaxed)) : 0;
    audio_.setExtraDelayMs(pacing + std::clamp(applied_.options.audioDelayMs, 0.0, 500.0));
}

// ---------------------------------------------------------------------------------------------------------
// The receiving threads

void Player::onVideoFrame(VideoFrame frame) {
    const int64_t now = frame.arrivalNs;
    const bool first = firstVideoNs_.load(std::memory_order_relaxed) == 0;
    if (first) firstVideoNs_ = now;
    lastVideoNs_ = now;
    videoRate_.tick(now);
    const FrameRateCheck::Result& checked = rateCheck_.add(frame);
    frame.rate = checked.rate;
    frame.steady = checked.steady;
    const int64_t interval = frame.intervalNs();
    if (previousArrivalNs_ != 0 && interval > 0 && !frame.format.isField()) {
        arrivalJitter_.add(std::abs(nsToMs(now - previousArrivalNs_ - interval)));
    }
    previousArrivalNs_ = now;

    std::optional<LumaThumbnail> thumbnail;
    if (now - lastThumbnailNs_ >= kThumbnailEveryNs) {
        lastThumbnailNs_ = now;
        thumbnail = makeThumbnail(frame);
    }
    const int width = frame.format.width, height = frame.format.pictureHeight();
    const FrameRate rate = frame.steady ? frame.rate : FrameRate{};  // Better say nothing than something wrong.
    update([&](PlayerInfo& info) {
        VideoFormat shown = frame.format;
        if (shown.field == FieldMode::Field1) shown.field = FieldMode::Field0;  // Alternating is not changing.
        const bool changed = !info.hasVideo || info.format != shown || info.color != frame.color || info.rate != rate ||
                             info.colorFromMetadata != frame.colorFromMetadata || info.pictureAspect != frame.pictureAspect;
        if (!changed) return false;
        info.hasVideo = true;
        info.format = shown;
        info.color = frame.color;
        info.colorFromMetadata = frame.colorFromMetadata;
        info.rate = rate;
        info.pictureAspect = frame.pictureAspect;
        info.content = detector_.guess();
        return true;
    });

    // The pacer watches every frame, so that it is ready the moment smooth playback is switched on.
    const int64_t due = pacer_.schedule(frame);
    pacingDelayMs_.store(static_cast<float>(pacer_.delayMs()), std::memory_order_relaxed);
    video_.submit(std::move(frame), smooth_.load(std::memory_order_relaxed) ? due : 0);

    // The rest can wait, but the frame could not.
    rateCheck_.evaluate();
    if (thumbnail && detector_.addFrame(*thumbnail, width, height)) {
        update([&](PlayerInfo& info) {
            info.content = detector_.guess();
            return true;
        });
    }

    if (first) {
        std::lock_guard lock(mutex_);
        attention_ = true;  // Have the control thread notice at once that we are live.
        wake_.notify_all();
    }
}

void Player::onAudioBlock(const AudioBlock& block) {
    lastAudioNs_ = block.arrivalNs;
    audio_.push(block);
    if (block.sampleRate != audioRate_ || block.channels != audioChannels_) {
        audioRate_ = block.sampleRate;
        audioChannels_ = block.channels;
        update([&](PlayerInfo& info) {
            info.audioRate = block.sampleRate;
            info.audioChannels = block.channels;
            return true;
        });
    }
}

void Player::onMetadata(std::string_view xml) {
    if (const auto tally = findXmlElement(xml, "ndi_tally_echo")) {
        const bool program = tally->get("on_program") == "true", preview = tally->get("on_preview") == "true";
        update([&](PlayerInfo& info) {
            const bool changed = info.onProgram != program || info.onPreview != preview;
            info.onProgram = program;
            info.onPreview = preview;
            return changed;
        });
    }
}

}  // namespace lp

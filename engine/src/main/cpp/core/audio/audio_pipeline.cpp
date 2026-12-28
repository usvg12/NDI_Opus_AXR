#include "core/audio/audio_pipeline.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

namespace lp {
namespace {

constexpr std::size_t kRingFrames = std::size_t{1} << 17;  // 2.7 s at 48 kHz.
constexpr int kChunkFrames = 256;
constexpr int kPhases = 256;
constexpr int kBaseTaps = 48;                // Flat to 19.6 kHz at 48 kHz, for half a millisecond of delay.
constexpr int kMaxTaps = 256;

constexpr double kInitialJitterMs = 4;
constexpr double kSafetyMs = 4;              // On top of the jitter actually seen.
constexpr double kMaxMarginMs = 120;
constexpr double kMaxJitterRiseMs = 10;      // Per event, so one freak stall does not cost minutes of delay.
constexpr double kJitterHoldSeconds = 10;    // Doubled each time that this proves to have been too short,
constexpr double kMaxJitterHoldSeconds = 600;
constexpr double kJitterDecayPerWindow = 0.1;

constexpr double kWindowSeconds = 0.5;
constexpr double kLevelGain = 0.12;          // Alpha and beta of the level and drift filter,
constexpr double kDriftGain = 0.0077;        // critically damped.
constexpr double kMaxInnovationMs = 4;       // One late packet must not look like a change in level.
constexpr double kShiftMs = 10;              // Two windows running this far out is a real change.
constexpr double kMaxDrift = 0.002;

constexpr double kSurplusMs = 60;            // Beyond this, catching up by speed alone takes too long.
constexpr double kPatienceSeconds = 0.1;     // How long there has to be a surplus before it is skipped, to begin with.
constexpr double kMaxPatienceSeconds = 1.2;
constexpr double kPauseSeconds = 0.5;        // A longer gap means the source went quiet, not that it was late.
constexpr double kNobodyListensSeconds = 0.2;  // Far beyond the time between two requests of any output.

// Small errors are mostly measurement noise, so they are corrected gently; large ones are worth hurrying over.
constexpr double kGentlePerMs = 0.00008;
constexpr double kHurriedPerMs = 0.0004;
constexpr double kGentleRangeMs = 3;
constexpr double kMaxCorrection = 0.006;     // A tenth of a semitone: not audible.

constexpr float kLimiterCeiling = 0.97f;
constexpr float kHeadroomPeak = 1.6f;

double besselI0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 32; ++k) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

float finiteOrZero(float x) { return std::fabs(x) < 64.0f ? x : 0.0f; }  // Also rejects NaN.

template <typename T>
void storeMax(std::atomic<T>& target, T value) {
    T current = target.load(std::memory_order_relaxed);
    while (value > current && !target.compare_exchange_weak(current, value, std::memory_order_release, std::memory_order_relaxed)) {
    }
}

}  // namespace

/// Single-producer, single-consumer ring of interleaved stereo frames.
class AudioPipeline::Ring {
public:
    Ring() : data_(kRingFrames * 2) {}

    void write(const float* frames, std::size_t count) {
        const std::size_t w = write_.load(std::memory_order_relaxed);
        count = std::min(count, kRingFrames - (w - read_.load(std::memory_order_acquire)));
        const std::size_t at = w & (kRingFrames - 1);
        const std::size_t first = std::min(count, kRingFrames - at);
        std::copy_n(frames, first * 2, data_.begin() + static_cast<std::ptrdiff_t>(at * 2));
        std::copy_n(frames + first * 2, (count - first) * 2, data_.begin());
        write_.store(w + count, std::memory_order_release);
    }

    /// Frames written, and given back, since the beginning. For the thread that does so.
    std::size_t written() const { return write_.load(std::memory_order_relaxed); }
    std::size_t consumed() const { return read_.load(std::memory_order_relaxed); }

    std::size_t readable() const {
        return write_.load(std::memory_order_acquire) - read_.load(std::memory_order_relaxed);
    }

    /// Copies frames starting `offset` past the read index. The range must be readable.
    void peek(std::size_t offset, float* out, std::size_t count) const {
        const std::size_t at = (read_.load(std::memory_order_relaxed) + offset) & (kRingFrames - 1);
        const std::size_t first = std::min(count, kRingFrames - at);
        std::copy_n(data_.begin() + static_cast<std::ptrdiff_t>(at * 2), first * 2, out);
        std::copy_n(data_.begin(), (count - first) * 2, out + first * 2);
    }

    void consume(std::size_t count) {
        read_.store(read_.load(std::memory_order_relaxed) + count, std::memory_order_release);
    }

private:
    std::vector<float> data_;
    std::atomic<std::size_t> write_{0};
    std::atomic<std::size_t> read_{0};
};

/// Windowed-sinc interpolation filters at kPhases positions between input samples.
struct AudioPipeline::Converter {
    Converter(int inputRate, int outputRate)
        : rate(inputRate),
          ratio(static_cast<double>(inputRate) / outputRate),
          taps(std::min(kMaxTaps, kBaseTaps * static_cast<int>(std::ceil(std::max(1.0, ratio))))),
          table(static_cast<std::size_t>((kPhases + 1) * taps)) {
        constexpr double kBeta = 9;
        const double cutoff = std::min(1.0, 1 / ratio) * 0.94;
        const double halfWidth = taps / 2.0;
        for (int phase = 0; phase <= kPhases; ++phase) {
            const double fraction = static_cast<double>(phase) / kPhases;
            float* row = &table[static_cast<std::size_t>(phase * taps)];
            double sum = 0;
            for (int k = 0; k < taps; ++k) {
                const double t = k - history() - fraction;
                const double x = std::numbers::pi * cutoff * t;
                const double sinc = std::fabs(x) < 1e-9 ? 1 : std::sin(x) / x;
                const double edge = t / halfWidth;
                const double window = std::fabs(edge) >= 1 ? 0 : besselI0(kBeta * std::sqrt(1 - edge * edge));
                row[k] = static_cast<float>(sinc * window);
                sum += row[k];
            }
            for (int k = 0; k < taps; ++k) row[k] = static_cast<float>(row[k] / sum);
        }
    }

    /// Input frames needed before the one being interpolated from; taps / 2 are needed from it onwards.
    int history() const { return taps / 2 - 1; }

    const int rate;
    const double ratio;
    const int taps;
    std::vector<float> table;
};

AudioPipeline::AudioPipeline(int outputSampleRate, int64_t (*clock)())
    : outputRate_(outputSampleRate), clock_(clock), ring_(std::make_unique<Ring>()), jitterMs_(kInitialJitterMs) {
    const int maxRatio = 384000 / outputSampleRate + 1;
    scratch_.resize(static_cast<std::size_t>((kChunkFrames * (maxRatio + 1) + kMaxTaps + 2) * 2));
    fadeBuffer_.resize(static_cast<std::size_t>(kChunkFrames * 2));
}

AudioPipeline::~AudioPipeline() {
    delete pending_.load();
    delete retired_.load();
    delete active_;
}

void AudioPipeline::setChannels(ChannelSelection selection) {
    channels_.store(static_cast<uint32_t>(selection.mode) | static_cast<uint32_t>(std::max(selection.first, 0)) << 8,
                    std::memory_order_relaxed);
}

AudioPipeline::Settings AudioPipeline::settings() const {
    const uint32_t packed = channels_.load(std::memory_order_relaxed);
    return {volume_.load(std::memory_order_relaxed), muted_.load(std::memory_order_relaxed),
            {static_cast<ChannelSelection::Mode>(packed & 0xFF), static_cast<int>(packed >> 8)}, reference_.load(std::memory_order_relaxed)};
}

// ---------------------------------------------------------------------------------------------------------
// Capture side

void AudioPipeline::mixDown(const AudioBlock& block, float* out) const {
    const uint32_t packed = channels_.load(std::memory_order_relaxed);
    const auto mode = static_cast<ChannelSelection::Mode>(packed & 0xFF);
    const int n = block.samples;
    const int last = block.channels - 1;

    if (mode == ChannelSelection::Mode::Sum) {
        std::fill_n(out, n * 2, 0.0f);
        const float scale = 1 / std::sqrt(static_cast<float>(block.channels));
        for (int c = 0; c < block.channels; ++c) {
            const float* in = block.channel(c);
            for (int i = 0; i < n; ++i) out[i * 2] += finiteOrZero(in[i]) * scale;
        }
        for (int i = 0; i < n; ++i) out[i * 2 + 1] = out[i * 2];
        return;
    }
    if (mode == ChannelSelection::Mode::Auto && block.channels == 6) {
        // L R C LFE Ls Rs. The overall -3 dB leaves the occasional peak for the limiter.
        const float *l = block.channel(0), *r = block.channel(1), *c = block.channel(2);
        const float *ls = block.channel(4), *rs = block.channel(5);
        constexpr float k = std::numbers::sqrt2_v<float> / 2;
        for (int i = 0; i < n; ++i) {
            const float centre = finiteOrZero(c[i]) * k;
            out[i * 2] = k * (finiteOrZero(l[i]) + centre + finiteOrZero(ls[i]) * k);
            out[i * 2 + 1] = k * (finiteOrZero(r[i]) + centre + finiteOrZero(rs[i]) * k);
        }
        return;
    }
    const int first = mode == ChannelSelection::Mode::Pair ? std::min(static_cast<int>(packed >> 8), last) : 0;
    const float* l = block.channel(first);
    const float* r = block.channel(std::min(first + 1, last));
    for (int i = 0; i < n; ++i) {
        out[i * 2] = finiteOrZero(l[i]);
        out[i * 2 + 1] = finiteOrZero(r[i]);
    }
}

void AudioPipeline::push(const AudioBlock& block) {
    delete retired_.exchange(nullptr, std::memory_order_acq_rel);
    if (block.samples <= 0 || block.channels <= 0 || block.sampleRate <= 0) return;

    if (block.sampleRate != inputRate_) {
        inputRate_ = block.sampleRate;
        delete pending_.exchange(new Converter(inputRate_, outputRate_), std::memory_order_acq_rel);
    }
    statRate_.store(block.sampleRate, std::memory_order_relaxed);
    statChannels_.store(block.channels, std::memory_order_relaxed);

    mixBuffer_.resize(static_cast<std::size_t>(block.samples) * 2);
    mixDown(block, mixBuffer_.data());

    float peakL = 0, peakR = 0;
    for (std::size_t i = 0; i < mixBuffer_.size(); i += 2) {
        peakL = std::max(peakL, std::fabs(mixBuffer_[i]));
        peakR = std::max(peakR, std::fabs(mixBuffer_[i + 1]));
    }
    if (loudnessReset_.exchange(false, std::memory_order_acq_rel)) {
        loudBlocks_ = 0;
        headroomDetected_.store(false, std::memory_order_relaxed);
    }
    // A source that treats 1.0 as full scale never goes meaningfully above it; one that treats it as the
    // reference level does so all the time.
    if (std::max(peakL, peakR) > kHeadroomPeak) {
        if (++loudBlocks_ >= 3) headroomDetected_.store(true, std::memory_order_relaxed);
    }
    storeMax(peakLeft_, peakL);
    storeMax(peakRight_, peakR);

    // Until render() has picked up the new filter, the ring may hold audio at the old rate.
    if (pending_.load(std::memory_order_acquire)) return;
    const double arrival = seconds() - static_cast<double>(ring_->written()) / inputRate_;
    ring_->write(mixBuffer_.data(), static_cast<std::size_t>(block.samples));
    storeMax(arrival_, arrival);
}

// ---------------------------------------------------------------------------------------------------------
// Output side (real time)

double AudioPipeline::step() const { return active_->ratio * (1 + correction_); }

double AudioPipeline::availableFrames() const {
    return static_cast<double>(ring_->readable()) - position_ - active_->taps / 2.0;
}

/// When the device might ask for input, less the length of all the input before it. A packet's reserve is this less its
/// arrival.
double AudioPipeline::deadline() const {
    return due_ - (static_cast<double>(ring_->consumed()) + position_ + active_->taps / 2.0) / active_->rate;
}

double AudioPipeline::marginMs() const { return std::min(kSafetyMs + jitterMs_, kMaxMarginMs); }

/// What the smallest reserve should be.
double AudioPipeline::targetMs() const {
    return marginMs() + static_cast<double>(extraDelayMs_.load(std::memory_order_relaxed));
}

/// Forgets the sound that is waiting, but nothing that has been learned about the network.
void AudioPipeline::dropBacklog() {
    arrival_.exchange(-kNever, std::memory_order_acquire);  // First, so that no sound is ever left without.
    ring_->consume(ring_->readable());
    playing_ = false;
    position_ = active_ ? active_->history() : 0;
    pendingSkip_ = 0;
    skippedSeconds_ = 0;
    lastArrival_ = -kNever;
    dryDeadline_ = kNever;
}

void AudioPipeline::restart() {
    dropBacklog();
    drift_ = 0;
    jitterMs_ = kInitialJitterMs;
    calmSeconds_ = 0;
    holdSeconds_ = kJitterHoldSeconds;
    forgetting_ = false;
    patienceSeconds_ = kPatienceSeconds;
}

void AudioPipeline::startWindow() {
    windowLeastMs_ = kNever;
    windowSumFrames_ = 0;
    windowElapsed_ = 0;
}

void AudioPipeline::adoptPending() {
    Converter* next = pending_.exchange(nullptr, std::memory_order_acq_rel);
    if (!next) return;
    delete retired_.exchange(active_, std::memory_order_acq_rel);  // Always null in practice: push() clears it.
    active_ = next;
    restart();
}

void AudioPipeline::trackDevice(int frames) {
    const double previous = std::exchange(now_, seconds());
    const bool pause = now_ - previous > kNobodyListensSeconds;
    if (pause) dropBacklog();
    if (pause || now_ - paceSince_ >= kWindowSeconds) {
        paceBefore_ = pause ? kNever : pace_;
        pace_ = kNever;
        paceSince_ = now_;
    }
    const double before = static_cast<double>(taken_) / outputRate_;
    taken_ += frames;
    pace_ = std::min(pace_, now_ - static_cast<double>(taken_) / outputRate_);
    due_ = std::min(pace_, paceBefore_) + before;
}

/// Returns how many of the frames should still be silent. After that, playback begins.
int AudioPipeline::advanceBuffering(int frames) {
    lastArrival_ = std::max(lastArrival_, arrival_.exchange(-kNever, std::memory_order_acquire));
    if (availableFrames() < frames * step() + 1 || lastArrival_ == -kNever) return frames;

    if (dryDeadline_ < kNever) {
        const double lateSeconds = lastArrival_ - dryDeadline_;
        if (lateSeconds < kPauseSeconds || lateSeconds < skippedSeconds_) {
            statUnderruns_.fetch_add(1, std::memory_order_relaxed);
            if (lateSeconds < skippedSeconds_) {
                // Without the last skip it would not have run dry: sound always comes in lumps as big as that here.
                patienceSeconds_ = std::min(patienceSeconds_ * 2, kMaxPatienceSeconds);
            } else {
                if (std::exchange(forgetting_, false)) holdSeconds_ = std::min(holdSeconds_ * 2, kMaxJitterHoldSeconds);
                observeJitter(jitterMs_ + lateSeconds * 1000);  // That much more than the margin allowed for.
            }
        }
        skippedSeconds_ = 0;
        dryDeadline_ = kNever;
    }

    // Every frame of silence adds to the reserve of all that comes after it.
    const double missingMs = targetMs() - (deadline() - lastArrival_) * 1000;
    const double silent = std::max(0.0, std::ceil(missingMs * outputRate_ / 1000));
    if (silent >= frames) return frames;

    due_ += silent / outputRate_;
    playing_ = true;
    lastArrival_ = -kNever;
    levelKnown_ = false;
    surplusMs_ = kNever;
    surplusSince_ = now_;
    startWindow();
    correction_ = correctionTarget_ = drift_;
    fadeInRemaining_ = outputRate_ / 200;
    return static_cast<int>(silent);
}

void AudioPipeline::render(float* out, int frames) {
    trackDevice(frames);
    if (flushRequested_.exchange(false, std::memory_order_acq_rel)) restart();
    adoptPending();

    const int silent = playing_ ? 0 : active_ ? advanceBuffering(frames) : frames;
    int done = silent;
    while (done < frames && playing_) {
        const int chunk = std::min(kChunkFrames, frames - done);
        renderChunk(out + done * 2, chunk);
        done += chunk;
    }
    std::fill_n(out, silent * 2, 0.0f);
    std::fill_n(out + done * 2, (frames - done) * 2, 0.0f);
    if (done > silent) applyGain(out + silent * 2, done - silent);

    statPlaying_.store(playing_, std::memory_order_relaxed);
    statMarginMs_.store(static_cast<float>(marginMs()), std::memory_order_relaxed);
}

void AudioPipeline::renderChunk(float* out, int frames) {
    const double s = step();
    const double available = availableFrames();
    if (available < frames * s + 1) {
        // Ran dry: play what there is, fading out, and hold the position so that nothing is skipped.
        dryDeadline_ = deadline();
        const int playable = std::clamp(static_cast<int>((available - 1) / s), 0, frames);
        if (playable > 0) {
            resample(position_, s, out, playable);
            position_ += playable * s;
            const int fade = std::min(playable, 128);
            for (int i = 0; i < fade; ++i) {
                const float g = static_cast<float>(fade - 1 - i) / static_cast<float>(fade);
                out[(playable - fade + i) * 2] *= g;
                out[(playable - fade + i) * 2 + 1] *= g;
            }
        }
        std::fill_n(out + playable * 2, (frames - playable) * 2, 0.0f);
        playing_ = false;
        pendingSkip_ = 0;
    } else {
        resample(position_, s, out, frames);
        if (pendingSkip_ > 0 && available - pendingSkip_ >= frames * s + 1) {
            resample(position_ + pendingSkip_, s, fadeBuffer_.data(), frames);
            for (int i = 0; i < frames; ++i) {
                const float mix = static_cast<float>(i + 1) / static_cast<float>(frames);
                out[i * 2] += (fadeBuffer_[static_cast<std::size_t>(i * 2)] - out[i * 2]) * mix;
                out[i * 2 + 1] += (fadeBuffer_[static_cast<std::size_t>(i * 2 + 1)] - out[i * 2 + 1]) * mix;
            }
            position_ += pendingSkip_;
            skippedSeconds_ = pendingSkip_ / active_->rate;
        }
        pendingSkip_ = 0;
        position_ += frames * s;
        due_ += static_cast<double>(frames) / outputRate_;
        trackLevel(frames);
    }

    // Give back input that no future output can need.
    const int history = active_->history();
    const auto whole = static_cast<int64_t>(position_) - history;
    if (whole > 0) {
        ring_->consume(static_cast<std::size_t>(whole));
        position_ -= static_cast<double>(whole);
    }
}

void AudioPipeline::trackLevel(int frames) {
    correction_ += (correctionTarget_ - correction_) * std::min(1.0, frames / (0.05 * outputRate_));

    windowSumFrames_ += availableFrames() * frames;
    windowElapsed_ += frames;
    const double reserveMs = (deadline() - arrival_.exchange(-kNever, std::memory_order_acquire)) * 1000;
    windowLeastMs_ = std::min(windowLeastMs_, reserveMs);

    surplusMs_ = std::min(surplusMs_, reserveMs - targetMs());
    if (surplusMs_ < kSurplusMs) {
        surplusMs_ = kNever;
        surplusSince_ = now_;
    } else if (surplusMs_ < kNever && now_ - surplusSince_ >= patienceSeconds_) {
        // For all this time every packet has come far too early to be of any use, so that is pure delay. It remains of
        // a stall, after which the network has delivered everything at once.
        pendingSkip_ = std::floor(surplusMs_ * active_->rate / 1000);
        surplusMs_ = kNever;
        surplusSince_ = now_;
        levelKnown_ = false;
        correctionTarget_ = drift_;
        startWindow();
        return;
    }

    // Big packets can take longer than that.
    if (windowElapsed_ < kWindowSeconds * outputRate_ || windowLeastMs_ == kNever) return;
    endOfWindow();
    startWindow();
}

void AudioPipeline::endOfWindow() {
    skippedSeconds_ = 0;  // It has gone well for a whole window since.
    const double windowMs = 1000.0 * windowElapsed_ / outputRate_;

    if (levelKnown_) {
        // What our own speed change should have done to the level, given how the clocks differ.
        levelMs_ -= (correctionTarget_ - drift_) * windowMs;
        const double innovation = windowLeastMs_ - levelMs_;
        observeJitter(-innovation);
        shifts_ = std::fabs(innovation) > kShiftMs ? shifts_ + 1 : 0;
        if (shifts_ >= 2) {
            levelMs_ = windowLeastMs_;
            shifts_ = 0;
        } else {
            const double limited = std::clamp(innovation, -kMaxInnovationMs, kMaxInnovationMs);
            levelMs_ += kLevelGain * limited;
            drift_ = std::clamp(drift_ + kDriftGain * limited / windowMs, -kMaxDrift, kMaxDrift);
        }
    } else {
        levelKnown_ = true;
        levelMs_ = windowLeastMs_;
        shifts_ = 0;
    }

    const double errorMs = levelMs_ - targetMs();
    const double hurry = std::copysign(std::max(0.0, std::fabs(errorMs) - kGentleRangeMs) * kHurriedPerMs, errorMs);
    correctionTarget_ = std::clamp(drift_ + errorMs * kGentlePerMs + hurry, -kMaxCorrection, kMaxCorrection);

    statBufferedMs_.store(static_cast<float>(1000 * windowSumFrames_ / windowElapsed_ / active_->rate), std::memory_order_relaxed);
    statPpm_.store(static_cast<float>(correctionTarget_ * 1e6), std::memory_order_relaxed);
}

/// `dipMs` is how far below its usual level the smallest reserve was.
void AudioPipeline::observeJitter(double dipMs) {
    if (dipMs > jitterMs_) {
        jitterMs_ = std::min({dipMs, jitterMs_ + kMaxJitterRiseMs, kMaxMarginMs});
        calmSeconds_ = 0;
        return;
    }
    if (dipMs > jitterMs_ * 0.7) calmSeconds_ = 0;  // Still in use.
    calmSeconds_ += kWindowSeconds;
    if (calmSeconds_ > holdSeconds_) {
        jitterMs_ = std::max(0.0, jitterMs_ - kJitterDecayPerWindow);
        forgetting_ = true;
    }
}

void AudioPipeline::resample(double position, double s, float* out, int frames) {
    const Converter& c = *active_;
    const int taps = c.taps;
    const auto start = static_cast<std::size_t>(position) - static_cast<std::size_t>(c.history());
    const auto end = static_cast<std::size_t>(position + (frames - 1) * s) + static_cast<std::size_t>(taps / 2) + 1;
    ring_->peek(start, scratch_.data(), end - start);

    double at = position - static_cast<double>(start) - c.history();  // Relative to the filter's first tap.
    for (int i = 0; i < frames; ++i, at += s) {
        const auto whole = static_cast<std::size_t>(at);
        const double phase = (at - static_cast<double>(whole)) * kPhases;
        const auto index = static_cast<std::size_t>(phase);
        const auto blend = static_cast<float>(phase - static_cast<double>(index));
        const float* a = &c.table[index * static_cast<std::size_t>(taps)];
        const float* b = a + taps;
        const float* in = &scratch_[whole * 2];
        float left = 0, right = 0;
        {
#ifdef __clang__
#pragma clang fp reassociate(on)
#endif
            for (int k = 0; k < taps; ++k) {
                const float h = a[k] + (b[k] - a[k]) * blend;
                left += h * in[k * 2];
                right += h * in[k * 2 + 1];
            }
        }
        out[i * 2] = left;
        out[i * 2 + 1] = right;
    }
}

void AudioPipeline::applyGain(float* out, int frames) {
    float reference = 1;
    switch (reference_.load(std::memory_order_relaxed)) {
        case LevelReference::Auto: reference = headroomDetected_.load(std::memory_order_relaxed) ? 0.1f : 1.0f; break;
        case LevelReference::FullScale: reference = 1; break;
        case LevelReference::Smpte: reference = 0.1f; break;
        case LevelReference::Ebu: reference = 0.12589254f; break;
    }
    const float volume = std::clamp(volume_.load(std::memory_order_relaxed), 0.0f, 4.0f);
    const float target = muted_.load(std::memory_order_relaxed) ? 0 : volume * reference;
    const float glide = 1 / (0.005f * static_cast<float>(outputRate_));
    const float release = 1 / (0.1f * static_cast<float>(outputRate_));
    const int fadeLength = outputRate_ / 200;

    for (int i = 0; i < frames; ++i) {
        gain_ += (target - gain_) * glide;
        float g = gain_;
        if (fadeInRemaining_ > 0) {
            g *= 1 - static_cast<float>(fadeInRemaining_) / static_cast<float>(fadeLength);
            --fadeInRemaining_;
        }
        const float left = out[i * 2] * g, right = out[i * 2 + 1] * g;
        const float peak = std::max(std::fabs(left), std::fabs(right));
        const float wanted = peak > kLimiterCeiling ? kLimiterCeiling / peak : 1;
        limiterGain_ = wanted < limiterGain_ ? wanted : limiterGain_ + (1 - limiterGain_) * release;
        const float limited = std::min(limiterGain_, wanted);
        out[i * 2] = left * limited;
        out[i * 2 + 1] = right * limited;
    }
}

AudioPipeline::Stats AudioPipeline::stats() {
    Stats s;
    s.playing = statPlaying_.load(std::memory_order_relaxed);
    s.sampleRate = statRate_.load(std::memory_order_relaxed);
    s.channels = statChannels_.load(std::memory_order_relaxed);
    s.underruns = statUnderruns_.load(std::memory_order_relaxed);
    s.bufferedMs = static_cast<double>(statBufferedMs_.load(std::memory_order_relaxed));
    s.marginMs = static_cast<double>(statMarginMs_.load(std::memory_order_relaxed));
    s.correctionPpm = static_cast<double>(statPpm_.load(std::memory_order_relaxed));
    s.peakLeft = peakLeft_.exchange(0, std::memory_order_relaxed);
    s.peakRight = peakRight_.exchange(0, std::memory_order_relaxed);
    s.headroomDetected = headroomDetected_.load(std::memory_order_relaxed);
    return s;
}

}  // namespace lp

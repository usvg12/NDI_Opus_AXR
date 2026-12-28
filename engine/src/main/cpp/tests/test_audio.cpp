#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

#include "core/audio/audio_pipeline.h"
#include "core/base/clock.h"
#include "tests/testing.h"

using namespace lp;

namespace {

/// A sender producing a sine, with its own clock, packet size and network delay, feeding a pipeline that an
/// output device drains. Everything runs in simulated time, so results are exactly repeatable.
struct Simulation {
    int inputRate = 48000;
    int outputRate = 48000;
    int channels = 2;
    int packet = 800;
    int callback = 192;
    double senderPpm = 0;
    double frequency = 997;
    double amplitude = 0.5;
    std::function<double(int)> delayMs = [](int) { return 1.0; };

    std::vector<float> output;             ///< Interleaved stereo, everything rendered.
    std::vector<AudioPipeline::Stats> history;  ///< After each callback.

    void run(AudioPipeline& pipeline, double seconds) {
        std::vector<float> planar(static_cast<std::size_t>(packet * channels));
        int packetIndex = 0;
        std::vector<std::pair<double, int>> inFlight;  // Arrival time (s), packet index.
        const double packetSeconds = packet / (inputRate * (1 + senderPpm * 1e-6));
        double lastArrival = 0;
        const int callbacks = static_cast<int>(seconds * outputRate / callback);
        for (int i = 0; i < callbacks; ++i) {
            const double now = static_cast<double>(i) * callback / outputRate;
            while ((packetIndex + 1) * packetSeconds <= now) {
                const double arrival = std::max(lastArrival, (packetIndex + 1) * packetSeconds + delayMs(packetIndex) / 1000);
                inFlight.emplace_back(arrival, packetIndex++);
                lastArrival = arrival;     // TCP-like: packets are delayed, never reordered.
            }
            while (!inFlight.empty() && inFlight.front().first <= now) {
                for (int s = 0; s < packet; ++s) {
                    const double t = (static_cast<double>(inFlight.front().second) * packet + s) / inputRate;
                    const auto v = static_cast<float>(amplitude * std::sin(2 * std::numbers::pi * frequency * t));
                    for (int c = 0; c < channels; ++c) planar[static_cast<std::size_t>(c * packet + s)] = v;
                }
                AudioBlock block;
                block.sampleRate = inputRate;
                block.channels = channels;
                block.samples = packet;
                block.data = reinterpret_cast<const uint8_t*>(planar.data());
                block.channelStrideBytes = packet * static_cast<int>(sizeof(float));
                pipeline.push(block);
                inFlight.erase(inFlight.begin());
            }
            const std::size_t at = output.size();
            output.resize(at + static_cast<std::size_t>(callback * 2));
            pipeline.render(&output[at], callback);
            history.push_back(pipeline.stats());
        }
    }

    /// Signal-to-noise ratio of a stretch of the left channel, against the best-fitting sine near `frequency`.
    double snrDb(double fromSeconds, double toSeconds) const {
        const auto first = static_cast<std::size_t>(fromSeconds * outputRate), last = static_cast<std::size_t>(toSeconds * outputRate);
        double bestResidual = std::numeric_limits<double>::max(), power = 0;
        for (std::size_t i = first; i < last; ++i) power += static_cast<double>(output[i * 2]) * static_cast<double>(output[i * 2]);
        // The pitch is off by up to the clock correction; find it by golden-section search on the residual.
        const auto residual = [&](double f) {
            const double w = 2 * std::numbers::pi * f / outputRate;
            double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0;
            for (std::size_t i = first; i < last; ++i) {
                const double s = std::sin(w * static_cast<double>(i)), c = std::cos(w * static_cast<double>(i));
                const auto x = static_cast<double>(output[i * 2]);
                ss += s * s, sc += s * c, cc += c * c, xs += x * s, xc += x * c;
            }
            const double det = ss * cc - sc * sc;
            const double a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
            return power - a * xs - b * xc;
        };
        double lo = frequency * 0.9985, hi = frequency * 1.0015;
        for (int grid = 0; grid <= 60; ++grid) {
            const double f = lo + (hi - lo) * grid / 60;
            const double r = residual(f);
            if (r < bestResidual) bestResidual = r, frequencyFound = f;
        }
        double a = frequencyFound - (hi - lo) / 60, b = frequencyFound + (hi - lo) / 60;
        for (int i = 0; i < 40; ++i) {
            const double m1 = b - (b - a) * 0.618034, m2 = a + (b - a) * 0.618034;
            if (residual(m1) < residual(m2)) b = m2;
            else a = m1;
        }
        frequencyFound = (a + b) / 2;
        bestResidual = std::max(residual(frequencyFound), 1e-30);
        return 10 * std::log10(power / bestResidual);
    }

    /// The best of several short stretches, so that what is measured is the resampler and not the (inaudibly
    /// slow) wander of the playback speed. That is checked separately.
    double bestSnrDb(double fromSeconds) const {
        double best = 0;
        for (int i = 0; i < 10; ++i) best = std::max(best, snrDb(fromSeconds + i * 0.1, fromSeconds + i * 0.1 + 0.08));
        return best;
    }

    /// Mean and worst deviation of the playback speed from `fromSeconds` on.
    std::pair<double, double> correctionPpm(double fromSeconds) const {
        const auto first = static_cast<std::size_t>(fromSeconds * outputRate / callback);
        double sum = 0, worst = 0;
        for (std::size_t i = first; i < history.size(); ++i) sum += history[i].correctionPpm;
        const double mean = sum / static_cast<double>(history.size() - first);
        for (std::size_t i = first; i < history.size(); ++i) worst = std::max(worst, std::fabs(history[i].correctionPpm - mean));
        return {mean, worst};
    }

    int silentCallbacks(double fromSeconds) const {
        int n = 0;
        for (auto i = static_cast<std::size_t>(fromSeconds * outputRate / callback); i < output.size() / 2 / static_cast<std::size_t>(callback); ++i) {
            bool silent = true;
            for (std::size_t k = 0; k < static_cast<std::size_t>(callback * 2); ++k) silent = silent && output[i * static_cast<std::size_t>(callback) * 2 + k] == 0;
            n += silent;
        }
        return n;
    }

    mutable double frequencyFound = 0;
};

AudioBlock blockOf(const std::vector<float>& planar, int channels, int rate = 48000) {
    AudioBlock b;
    b.sampleRate = rate;
    b.channels = channels;
    b.samples = static_cast<int>(planar.size()) / channels;
    b.data = reinterpret_cast<const uint8_t*>(planar.data());
    b.channelStrideBytes = b.samples * static_cast<int>(sizeof(float));
    return b;
}

/// Pushes the same constant-valued block until the output settles and returns the last frame.
std::pair<float, float> settledOutput(AudioPipeline& p, const std::vector<float>& planar, int channels) {
    std::vector<float> out(480 * 2);
    for (int i = 0; i < 100; ++i) {
        p.push(blockOf(planar, channels));
        p.render(out.data(), 480);
    }
    return {out[out.size() - 2], out[out.size() - 1]};
}

std::vector<float> constantChannels(std::initializer_list<float> values, int samples = 480) {
    std::vector<float> planar;
    for (float v : values) planar.insert(planar.end(), static_cast<std::size_t>(samples), v);
    return planar;
}

}  // namespace

TEST(audio_is_transparent_when_clocks_agree) {
    AudioPipeline p(48000);
    Simulation s;
    s.run(p, 6);
    CHECK_EQ(p.stats().underruns, int64_t{0});
    CHECK_EQ(s.silentCallbacks(0.5), 0);
    CHECK(s.bestSnrDb(4) > 90);
    CHECK(s.correctionPpm(4).second < 100);
}

TEST(audio_latency_is_small_on_a_clean_network) {
    AudioPipeline p(48000);
    Simulation s;
    s.run(p, 20);
    // One 16.7 ms packet comes and goes; beyond that only the margin should be waiting.
    CHECK(p.stats().bufferedMs < 24);
    CHECK(p.stats().marginMs <= 8);
}

TEST(audio_follows_the_senders_clock) {
    for (double ppm : {-300.0, -50.0, 50.0, 300.0}) {
        AudioPipeline p(48000);
        Simulation s;
        s.senderPpm = ppm;
        s.run(p, 60);
        CHECK_EQ(p.stats().underruns, int64_t{0});
        CHECK(p.stats().bufferedMs < 26);
        CHECK(s.bestSnrDb(50) > 85);
        const auto [mean, wander] = s.correctionPpm(40);
        CHECK_NEAR(mean, ppm, 40);
        CHECK(wander < 500);                // Less than a cent.
    }
}

TEST(audio_converts_sample_rates_cleanly) {
    for (const auto& [in, out] : {std::pair{44100, 48000}, {48000, 44100}, {96000, 48000}, {32000, 48000}}) {
        AudioPipeline p(out);
        Simulation s;
        s.inputRate = in;
        s.outputRate = out;
        s.packet = in / 60;
        s.run(p, 6);
        CHECK_EQ(p.stats().underruns, int64_t{0});
        CHECK(s.bestSnrDb(4) > 85);
        CHECK_NEAR(s.frequencyFound, 997, 0.5);
    }
}

TEST(audio_filters_out_what_the_output_cannot_carry) {
    // 30 kHz in a 96 kHz stream would fold down to 18 kHz at 48 kHz if it were not removed.
    AudioPipeline p(48000);
    Simulation s;
    s.inputRate = 96000;
    s.packet = 1600;
    s.frequency = 30000;
    s.run(p, 3);
    float peak = 0;
    for (std::size_t i = 48000 * 2; i < s.output.size(); ++i) peak = std::max(peak, std::fabs(s.output[i]));
    CHECK(peak < 0.5e-3f);
}

TEST(audio_adapts_to_jitter_and_recovers_latency_afterwards) {
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> d(0, 35);
    AudioPipeline p(48000);
    Simulation s;
    s.delayMs = [&](int packet) { return packet < 60 * 20 ? d(rng) : 1.0; };
    s.run(p, 100);
    const auto stats = p.stats();
    CHECK(stats.underruns <= 5);            // It learns, rather than breaking up continually.
    CHECK(s.silentCallbacks(12) <= 6);
    CHECK(stats.marginMs < 40);
    CHECK_EQ(s.silentCallbacks(25), 0);
}

TEST(audio_skips_ahead_after_a_long_stall) {
    AudioPipeline p(48000);
    Simulation s;
    // At 5 s the network stops for 300 ms and then delivers everything at once.
    s.delayMs = [](int packet) { return packet >= 300 && packet < 318 ? 300.0 - (packet - 300) * 16.67 : 1.0; };
    s.run(p, 9);
    CHECK(p.stats().bufferedMs < 45);       // Not still 300 ms behind...
    CHECK(p.stats().marginMs < 20);         // ...and not expecting the same again.
    CHECK_EQ(s.silentCallbacks(6), 0);
}

TEST(audio_starts_with_the_present_after_nobody_has_listened) {
    AudioPipeline p(48000);
    const std::vector<float> before = constantChannels({-0.5f, -0.5f}), now = constantChannels({0.5f, 0.5f});
    std::vector<float> out(480 * 2);
    // Once while it has been playing before, and once from the start. Far more than there is room for.
    for (int round = 0; round < 2; ++round) {
        for (int i = 0; i < 1000; ++i) p.push(blockOf(before, 2));
        p.dropBacklog();
        float lowest = 0, highest = 0;
        int silent = 0;
        for (int i = 0; i < 100; ++i) {
            p.push(blockOf(now, 2));
            p.render(out.data(), 480);
            const auto [low, high] = std::minmax_element(out.begin(), out.end());
            lowest = std::min(lowest, *low);
            highest = std::max(highest, *high);
            silent += *high == 0;
        }
        CHECK(lowest > -0.01f);
        CHECK_NEAR(highest, 0.5, 0.01);
        CHECK(silent <= 5);  // It takes no longer than any other start.
        CHECK_EQ(p.stats().underruns, int64_t{0});
    }
}

TEST(audio_pause_in_the_source_is_not_an_underrun) {
    AudioPipeline p(48000);
    const std::vector<float> planar = constantChannels({0.1f, 0.1f});
    std::vector<float> out(480 * 2);
    for (int i = 0; i < 100; ++i) p.push(blockOf(planar, 2)), p.render(out.data(), 480);
    for (int i = 0; i < 300; ++i) p.render(out.data(), 480);
    CHECK(!p.stats().playing);
    for (int i = 0; i < 100; ++i) p.push(blockOf(planar, 2)), p.render(out.data(), 480);
    CHECK(p.stats().playing);
    CHECK_EQ(p.stats().underruns, int64_t{0});
}

TEST(audio_channel_selection) {
    {
        AudioPipeline p(48000);
        const auto [l, r] = settledOutput(p, constantChannels({0.25f}), 1);
        CHECK_NEAR(l, 0.25, 0.005);
        CHECK_NEAR(r, 0.25, 0.005);
    }
    {
        AudioPipeline p(48000);
        const auto [l, r] = settledOutput(p, constantChannels({0.4f, 0, 0.2f, 0.9f, 0, 0.3f}), 6);
        CHECK_NEAR(l, 0.7071 * (0.4 + 0.2 * 0.7071), 0.005);          // The LFE channel is left out.
        CHECK_NEAR(r, 0.7071 * (0.2 * 0.7071 + 0.3 * 0.7071), 0.005);
    }
    {
        AudioPipeline p(48000);
        p.setChannels({ChannelSelection::Mode::Pair, 2});
        const auto [l, r] = settledOutput(p, constantChannels({0, 0, 0.1f, 0.2f}), 4);
        CHECK_NEAR(l, 0.1, 0.005);
        CHECK_NEAR(r, 0.2, 0.005);
        p.setChannels({ChannelSelection::Mode::Pair, 99});            // Beyond the end: the last channel.
        CHECK_NEAR(settledOutput(p, constantChannels({0, 0, 0.1f, 0.2f}), 4).first, 0.2, 0.005);
    }
    {
        AudioPipeline p(48000);
        p.setChannels({ChannelSelection::Mode::Sum, 0});
        CHECK_NEAR(settledOutput(p, constantChannels({0.1f, 0.2f, 0.3f, 0.2f}), 4).first, 0.4, 0.005);
    }
}

TEST(audio_never_exceeds_full_scale) {
    AudioPipeline p(48000);
    p.setLevelReference(LevelReference::FullScale);
    Simulation s;
    s.amplitude = 7;
    s.run(p, 2);
    float peak = 0;
    for (float v : s.output) peak = std::max(peak, std::fabs(v));
    CHECK(peak <= 0.971f);
    CHECK(peak > 0.9f);
}

TEST(audio_recognises_professional_levels) {
    AudioPipeline p(48000);
    CHECK_NEAR(settledOutput(p, constantChannels({3, 3}), 2).first, 0.3, 0.01);
    CHECK(p.stats().headroomDetected);
    p.flush();
    CHECK_NEAR(settledOutput(p, constantChannels({0.3f, 0.3f}), 2).first, 0.3, 0.01);
    CHECK(!p.stats().headroomDetected);
}

TEST(audio_survives_garbage) {
    AudioPipeline p(48000);
    std::vector<float> out(480 * 2);
    const float bad[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -1e30f};
    for (int i = 0; i < 200; ++i) {
        p.push(blockOf(constantChannels({bad[i % 3], 0.1f}), 2, i % 50 == 0 ? 44100 : 48000));
        p.render(out.data(), 480);
        for (float v : out) REQUIRE(std::isfinite(v));
    }
    AudioBlock empty;
    p.push(empty);
    p.render(out.data(), 1);
    p.render(out.data(), 0);
}

TEST(audio_mute_and_volume_ramp_without_clicks) {
    AudioPipeline p(48000);
    settledOutput(p, constantChannels({0.5f, 0.5f}), 2);
    p.setMuted(true);
    std::vector<float> out(480 * 2);
    const std::vector<float> planar = constantChannels({0.5f, 0.5f});
    float previous = 0.5f, biggestStep = 0;
    for (int i = 0; i < 10; ++i) {
        p.push(blockOf(planar, 2));
        p.render(out.data(), 480);
        for (std::size_t k = 0; k < out.size(); k += 2) {
            biggestStep = std::max(biggestStep, std::fabs(out[k] - previous));
            previous = out[k];
        }
    }
    CHECK(biggestStep < 0.01f);
    CHECK_NEAR(previous, 0, 1e-3);
}

TEST(audio_extra_delay_is_honoured) {
    AudioPipeline p(48000);
    p.setExtraDelayMs(100);
    Simulation s;
    s.run(p, 15);
    CHECK_NEAR(p.stats().bufferedMs, 100 + 8 + 8, 14);
    CHECK_EQ(p.stats().underruns, int64_t{0});
}

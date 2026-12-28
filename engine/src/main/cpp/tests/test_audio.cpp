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

double simulatedSeconds = 0;
int64_t simulatedClock() { return static_cast<int64_t>(simulatedSeconds * kNsPerSec); }

/// A sender producing a sine, with its own clock, packet size and network delay, feeding a pipeline that an
/// output device drains. Everything runs in simulated time, so results are exactly repeatable.
struct Simulation {
    int inputRate = 48000;
    int outputRate = 48000;
    int channels = 2;
    int packet = 800;
    int callback = 192;
    int atOnce = 1;                        ///< So many callbacks come in a row, a millisecond apart.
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
            const double now = static_cast<double>(i / atOnce * atOnce) * callback / outputRate + i % atOnce * 0.001;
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
                simulatedSeconds = inFlight.front().first;
                pipeline.push(block);
                inFlight.erase(inFlight.begin());
            }
            simulatedSeconds = now;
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
    for (int i = 0; i < 100; ++i, simulatedSeconds += 0.01) {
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
    AudioPipeline p(48000, simulatedClock);
    Simulation s;
    s.run(p, 6);
    CHECK_EQ(p.stats().underruns, int64_t{0});
    CHECK_EQ(s.silentCallbacks(0.5), 0);
    CHECK(s.bestSnrDb(4) > 90);
    CHECK(s.correctionPpm(4).second < 100);
}

TEST(audio_latency_is_small_on_a_clean_network) {
    AudioPipeline p(48000, simulatedClock);
    Simulation s;
    s.run(p, 20);
    // One 16.7 ms packet comes and goes; beyond that only the margin should be waiting.
    CHECK(p.stats().bufferedMs < 24);
    CHECK(p.stats().marginMs <= 8);
}

TEST(audio_follows_the_senders_clock) {
    for (double ppm : {-300.0, -50.0, 50.0, 300.0}) {
        AudioPipeline p(48000, simulatedClock);
        Simulation s;
        s.senderPpm = ppm;
        s.run(p, 80);
        CHECK_EQ(p.stats().underruns, int64_t{0});
        CHECK(p.stats().bufferedMs < 26);
        CHECK(s.bestSnrDb(70) > 85);
        const auto [mean, wander] = s.correctionPpm(60);
        CHECK_NEAR(mean, ppm, 40);
        CHECK(wander < 500);                // Less than a cent.
    }
}

TEST(audio_converts_sample_rates_cleanly) {
    for (const auto& [in, out] : {std::pair{44100, 48000}, {48000, 44100}, {96000, 48000}, {32000, 48000}}) {
        AudioPipeline p(out, simulatedClock);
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
    AudioPipeline p(48000, simulatedClock);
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
    AudioPipeline p(48000, simulatedClock);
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
    AudioPipeline p(48000, simulatedClock);
    Simulation s;
    // At 5 s the network stops for 300 ms and then delivers everything at once.
    s.delayMs = [](int packet) { return packet >= 300 && packet < 318 ? 300.0 - (packet - 300) * 16.67 : 1.0; };
    s.run(p, 9);
    CHECK(p.stats().bufferedMs < 45);       // Not still 300 ms behind...
    CHECK(p.stats().marginMs < 20);         // ...and not expecting the same again.
    CHECK_EQ(s.silentCallbacks(6), 0);
}

TEST(audio_is_back_in_the_present_soon_after_a_stall) {
    for (double stall : {0.2, 0.5, 2.0}) {
        AudioPipeline p(48000, simulatedClock);
        std::vector<float> out(192 * 2);
        double behind = 0;  // For how long the sound is more than a tenth of a second old, in seconds.
        int packet = 0;
        for (int i = 0; i < 250 * 8; ++i) {
            const double now = simulatedSeconds = i * 192 / 48000.0;
            // At 3 s the network stops, and then delivers everything at once.
            for (; (packet + 1) / 60.0 <= now && (now < 3 || now >= 3 + stall); ++packet) {
                std::vector<float> planar(1600);
                for (int k = 0; k < 800; ++k) planar[static_cast<std::size_t>(k)] = planar[static_cast<std::size_t>(800 + k)] = static_cast<float>(0.1 + (packet * 800 + k) / 48000.0 / 10);
                p.push(blockOf(planar, 2));
            }
            p.render(out.data(), 192);
            const double playing = (static_cast<double>(out.back()) - 0.1) * 10;  // The sound carries its own time.
            if (now >= 3 + stall && playing > 0 && now - playing > 0.1) behind += 192 / 48000.0;
        }
        CHECK(behind > 0.05);  // It takes a moment to know that this is not just one big packet.
        CHECK(behind < 0.15);
        CHECK(p.stats().bufferedMs < 45);
    }
}

TEST(audio_takes_packets_and_lumps_of_any_size) {
    for (double lumpMs : {100.0, 250.0, 400.0, 1000.0}) for (bool inOnePacket : {true, false}) {
        AudioPipeline p(48000, simulatedClock);
        Simulation s;
        if (inOnePacket) s.packet = static_cast<int>(lumpMs * 48);
        else s.delayMs = [&](int packet) { return std::ceil((packet + 1) * (1000 / 60.0) / lumpMs - 1e-9) * lumpMs - (packet + 1) * (1000 / 60.0); };
        s.run(p, 30);
        // The packets say how big they are. That small ones always come together, it has to find out.
        CHECK(p.stats().underruns <= (inOnePacket ? 0 : 5));
        CHECK_EQ(s.silentCallbacks(inOnePacket ? 2.1 : 7), 0);  // The first packet only announces the sample rate.
        CHECK(p.stats().bufferedMs < lumpMs / 2 + 60);
    }
}

TEST(audio_works_with_any_device) {
    for (const auto& [callback, atOnce] : {std::pair{96, 1}, {240, 4}, {960, 1}, {1440, 4}}) for (int packet : {800, 4800}) {
        std::mt19937 rng(3);
        std::uniform_real_distribution<double> delay(0, 8);
        AudioPipeline p(48000, simulatedClock);
        Simulation s;
        s.callback = callback;
        s.atOnce = atOnce;
        s.packet = packet;
        s.senderPpm = 170;                  // So that packets and callbacks meet in every possible way.
        s.delayMs = [&](int) { return delay(rng); };
        s.run(p, 60);
        CHECK(p.stats().underruns <= 1);
        CHECK_EQ(s.silentCallbacks(10), 0);
        // The margin and the jitter, half a packet, and half of what the device takes in a row.
        CHECK(p.stats().bufferedMs < 12 + packet / 96.0 + atOnce * callback / 96.0 + 8);
    }
}

TEST(audio_remembers_what_happens_rarely) {
    AudioPipeline p(16000, simulatedClock);
    Simulation s;
    s.inputRate = s.outputRate = 16000;
    s.packet = 320;
    s.callback = 160;
    s.delayMs = [](int packet) { return packet % 3000 == 1000 ? 25.0 : 1.0; };  // Every minute.
    s.run(p, 800);
    CHECK(p.stats().underruns <= 5);
    CHECK_EQ(p.stats().underruns, s.history[s.history.size() / 2].underruns);
    CHECK(p.stats().marginMs < 35);
}

TEST(audio_starts_with_the_present_after_nobody_has_listened) {
    const std::vector<float> before = constantChannels({-0.5f, -0.5f}), now = constantChannels({0.5f, 0.5f});
    std::vector<float> out(480 * 2);
    for (int pause : {30, 70, 1000}) {     // In hundredths of a second. The last is far more than there is room for.
        AudioPipeline p(48000, simulatedClock);
        // Once from the start, and once while it has been playing before.
        for (int round = 0; round < 2; ++round) {
            for (int i = 0; i < pause; ++i, simulatedSeconds += 0.01) p.push(blockOf(before, 2));
            float lowest = 0, highest = 0;
            int silent = 0;
            for (int i = 0; i < 100; ++i, simulatedSeconds += 0.01) {
                p.push(blockOf(now, 2));
                p.render(out.data(), 480);
                const auto [low, high] = std::minmax_element(out.begin(), out.end());
                lowest = std::min(lowest, *low);
                highest = std::max(highest, *high);
                silent += *high == 0;
            }
            CHECK(lowest > -0.01f);
            CHECK_NEAR(highest, 0.5, 0.01);
            CHECK(silent <= 5);            // It takes no longer than any other start.
            CHECK_EQ(p.stats().underruns, int64_t{0});
        }
    }
}

TEST(audio_pause_in_the_source_is_not_an_underrun) {
    AudioPipeline p(48000, simulatedClock);
    const std::vector<float> planar = constantChannels({0.1f, 0.1f});
    std::vector<float> out(480 * 2);
    const auto run = [&](int times, bool sound) {
        for (int i = 0; i < times; ++i, simulatedSeconds += 0.01) {
            if (sound) p.push(blockOf(planar, 2));
            p.render(out.data(), 480);
        }
    };
    run(100, true);
    CHECK(p.stats().playing);
    run(300, false);
    CHECK(!p.stats().playing);
    run(100, true);
    CHECK(p.stats().playing);
    CHECK_EQ(p.stats().underruns, int64_t{0});
}

TEST(audio_channel_selection) {
    {
        AudioPipeline p(48000, simulatedClock);
        const auto [l, r] = settledOutput(p, constantChannels({0.25f}), 1);
        CHECK_NEAR(l, 0.25, 0.005);
        CHECK_NEAR(r, 0.25, 0.005);
    }
    {
        AudioPipeline p(48000, simulatedClock);
        const auto [l, r] = settledOutput(p, constantChannels({0.4f, 0, 0.2f, 0.9f, 0, 0.3f}), 6);
        CHECK_NEAR(l, 0.7071 * (0.4 + 0.2 * 0.7071), 0.005);          // The LFE channel is left out.
        CHECK_NEAR(r, 0.7071 * (0.2 * 0.7071 + 0.3 * 0.7071), 0.005);
    }
    {
        AudioPipeline p(48000, simulatedClock);
        p.setChannels({ChannelSelection::Mode::Pair, 2});
        const auto [l, r] = settledOutput(p, constantChannels({0, 0, 0.1f, 0.2f}), 4);
        CHECK_NEAR(l, 0.1, 0.005);
        CHECK_NEAR(r, 0.2, 0.005);
        p.setChannels({ChannelSelection::Mode::Pair, 99});            // Beyond the end: the last channel.
        CHECK_NEAR(settledOutput(p, constantChannels({0, 0, 0.1f, 0.2f}), 4).first, 0.2, 0.005);
    }
    {
        AudioPipeline p(48000, simulatedClock);
        p.setChannels({ChannelSelection::Mode::Sum, 0});
        CHECK_NEAR(settledOutput(p, constantChannels({0.1f, 0.2f, 0.3f, 0.2f}), 4).first, 0.4, 0.005);
    }
}

TEST(audio_never_exceeds_full_scale) {
    AudioPipeline p(48000, simulatedClock);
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
    AudioPipeline p(48000, simulatedClock);
    CHECK_NEAR(settledOutput(p, constantChannels({3, 3}), 2).first, 0.3, 0.01);
    CHECK(p.stats().headroomDetected);
    p.flush();
    CHECK_NEAR(settledOutput(p, constantChannels({0.3f, 0.3f}), 2).first, 0.3, 0.01);
    CHECK(!p.stats().headroomDetected);
}

TEST(audio_survives_garbage) {
    AudioPipeline p(48000, simulatedClock);
    std::vector<float> out(480 * 2);
    const float bad[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -1e30f};
    for (int i = 0; i < 200; ++i, simulatedSeconds += 0.01) {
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
    AudioPipeline p(48000, simulatedClock);
    settledOutput(p, constantChannels({0.5f, 0.5f}), 2);
    p.setMuted(true);
    std::vector<float> out(480 * 2);
    const std::vector<float> planar = constantChannels({0.5f, 0.5f});
    float previous = 0.5f, biggestStep = 0;
    for (int i = 0; i < 10; ++i, simulatedSeconds += 0.01) {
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
    AudioPipeline p(48000, simulatedClock);
    p.setExtraDelayMs(100);
    Simulation s;
    s.run(p, 15);
    CHECK_NEAR(p.stats().bufferedMs, 100 + 8 + 8, 14);
    CHECK_EQ(p.stats().underruns, int64_t{0});
}

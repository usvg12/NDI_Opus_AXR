#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string_view>
#include <vector>

#include "core/base/clock.h"
#include "core/video/color.h"
#include "core/video/color_math.h"
#include "core/video/frame_pacer.h"
#include "core/video/frame_pool.h"
#include "core/video/frame_rate_check.h"
#include "core/video/stereo_detector.h"
#include "core/video/test_pattern.h"
#include "core/video/video_frame.h"
#include "tests/testing.h"

using namespace lp;

TEST(color_info_parses_documented_forms) {
    const auto hlg = parseColorInfo("<ndi_metadata_group>\n <ndi_color_info primaries=\"bt_2020\" transfer=\"bt_2100_hlg\" matrix=\"bt_2020\" /></ndi_metadata_group>");
    REQUIRE(hlg.has_value());
    CHECK(*hlg == (ColorDescription{Matrix::Bt2020, Transfer::Hlg, Primaries::Bt2020}));
    const auto pq = parseColorInfo("<ndi_color_info    transfer=\"bt_2100_pq\"    matrix=\"bt_2100\"    primaries=\"bt_2100\" /> ");
    REQUIRE(pq.has_value());
    CHECK(*pq == (ColorDescription{Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020}));
    const auto sd = parseColorInfo("<ndi_color_info primaries='bt_601' transfer='bt_601' matrix='bt_601'/>");
    REQUIRE(sd.has_value());
    CHECK(*sd == (ColorDescription{Matrix::Bt601, Transfer::Sdr, Primaries::Bt709}));
    CHECK(!parseColorInfo("<ndi_product long_name='x'/>").has_value());
    CHECK(!parseColorInfo("").has_value());
}

TEST(color_info_fills_in_missing_attributes) {
    CHECK(*parseColorInfo("<ndi_color_info transfer='bt_2100_pq'/>") == (ColorDescription{Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020}));
    CHECK(*parseColorInfo("<ndi_color_info/>") == ColorDescription{});
    CHECK(*parseColorInfo("<ndi_color_info transfer='nonsense' matrix='bt_709'/>") == ColorDescription{});
}

TEST(matrices_match_the_standards) {
    // BT.709 white, black and primaries, against published 8-bit code values.
    const Mat3 to = rgbToYcc(Matrix::Bt709);
    const auto code = [&](Vec3 rgb) {
        const Vec3 v = to * rgb;
        return Vec3{16 + 219 * v[0], 128 + 224 * v[1], 128 + 224 * v[2]};
    };
    const Vec3 green = code({0, 1, 0}), red = code({1, 0, 0}), white = code({1, 1, 1});
    CHECK_NEAR(green[0], 172.63, 0.01);
    CHECK_NEAR(green[1], 41.66, 0.05);
    CHECK_NEAR(green[2], 26.27, 0.05);
    CHECK_NEAR(red[0], 62.56, 0.01);
    CHECK_NEAR(red[2], 240, 1e-9);
    CHECK_NEAR(white[0], 235, 1e-9);
    CHECK_NEAR(white[1], 128, 1e-9);
    for (Matrix m : {Matrix::Bt601, Matrix::Bt709, Matrix::Bt2020}) {
        const Mat3 identity = yccToRgb(m) * rgbToYcc(m);
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) CHECK_NEAR(identity.m[i][j], i == j ? 1 : 0, 1e-12);
        }
    }
}

TEST(transfer_functions_match_reference_points) {
    CHECK_NEAR(pqInverseEotf(100.0 / 10000), 0.508078, 1e-5);
    CHECK_NEAR(pqInverseEotf(203.0 / 10000), 0.580689, 1e-5);
    CHECK_NEAR(pqInverseEotf(1000.0 / 10000), 0.751827, 1e-5);
    CHECK_NEAR(hlgOetf(1.0 / 12), 0.5, 1e-9);
    CHECK_NEAR(hlgOetf(1), 1, 1e-6);
    for (double v = 0; v <= 1; v += 0.01) {
        CHECK_NEAR(pqInverseEotf(pqEotf(v)), v, 1e-6);  // PQ's own floor: zero light encodes as 7e-7.
        CHECK_NEAR(hlgOetf(hlgInverseOetf(v)), v, 1e-9);
        CHECK_NEAR(srgbInverseEotf(srgbEotf(v)), v, 1e-6);
    }
    const Vec3 white = bt2020ToDisplayP3() * Vec3{1, 1, 1};
    for (double c : white) CHECK_NEAR(c, 1, 1e-9);
    // Published BT.2020 to BT.709 matrix.
    const Mat3 m = primariesToPrimaries(Primaries::Bt2020, Primaries::Bt709);
    CHECK_NEAR(m.m[0][0], 1.6605, 1e-4);
    CHECK_NEAR(m.m[0][1], -0.5876, 1e-4);
    CHECK_NEAR(m.m[2][1], -0.1006, 1e-4);
}

TEST(plane_layouts_follow_the_ndi_documentation) {
    const auto pa16 = describePlanes({PixelFormat::PA16, 1920, 1080, 3840, FieldMode::Progressive});
    REQUIRE(pa16.has_value());
    CHECK_EQ(pa16->count, 3);
    CHECK_EQ(pa16->plane[1].offset, std::size_t{3840 * 1080});
    CHECK_EQ(pa16->plane[2].offset, std::size_t{2 * 3840 * 1080});
    const auto uyva = describePlanes({PixelFormat::UYVA, 1922, 1082, 3872, FieldMode::Progressive});
    REQUIRE(uyva.has_value());
    CHECK_EQ(uyva->plane[0].width, 961);
    CHECK_EQ(uyva->plane[1].offset, std::size_t{3872 * 1082});
    CHECK_EQ(uyva->plane[1].strideBytes, std::size_t{1936});
    const auto nb4g = describePlanes({PixelFormat::NB4G, 1366, 768, 2752, FieldMode::Progressive});
    REQUIRE(nb4g.has_value());
    CHECK_EQ(nb4g->count, 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK_EQ(nb4g->plane[i].offset, i * 2752 * 768);
        CHECK_EQ(nb4g->plane[i].width, 1366);
        CHECK_EQ(nb4g->plane[i].height, 768);
        CHECK_EQ(nb4g->plane[i].strideBytes, std::size_t{2752});
    }
    CHECK(!describePlanes({PixelFormat::NB4G, 1366, 768, 2730, FieldMode::Progressive}));
    const auto na48 = describePlanes({PixelFormat::NA48, 1366, 768, 1366, FieldMode::Progressive});
    REQUIRE(na48.has_value());
    CHECK_EQ(na48->count, 3);
    CHECK(na48->plane[2].texel == PlaneTexel::R8 && na48->plane[2].offset == std::size_t{2 * 1366 * 768});
    const auto yv12 = describePlanes({PixelFormat::YV12, 640, 480, 640, FieldMode::Progressive});
    REQUIRE(yv12.has_value());
    CHECK(yv12->plane[1].offset > yv12->plane[2].offset);  // Cb is stored second.
}

TEST(tight_strides_fit_and_nothing_less_does) {
    for (int i = 0; i <= static_cast<int>(PixelFormat::NB4G); ++i) {
        const auto pixel = static_cast<PixelFormat>(i);
        for (int width : {1, 2, 64, 1366, 1920, 1921, kMaxFrameDimension}) {
            const int stride = tightStride(pixel, width);
            const bool halfPair = width % 2 == 1 && std::string_view(samplingOf(pixel)).starts_with("4:2:");
            CHECK_EQ(describePlanes({pixel, width, 8, stride, FieldMode::Progressive}).has_value(), !halfPair);
            CHECK(!describePlanes({pixel, width, 8, stride - 1, FieldMode::Progressive}).has_value());
        }
        for (int width : {0, -4, kMaxFrameDimension + 1, 1 << 30}) CHECK_EQ(tightStride(pixel, width), 0);
    }
}

TEST(nonsense_frame_descriptions_are_rejected) {
    const auto ok = [](int w, int h, int stride, PixelFormat p = PixelFormat::UYVY) {
        return describePlanes({p, w, h, stride, FieldMode::Progressive}).has_value();
    };
    CHECK(ok(1920, 1080, 3840));
    CHECK(!ok(0, 1080, 3840));
    CHECK(!ok(1920, -1, 3840));
    CHECK(!ok(1920, 1080, 0));
    CHECK(!ok(1920, 1080, -3840));
    CHECK(!ok(1920, 1080, 1920));
    CHECK(!ok(1 << 30, 1 << 30, 1 << 30));
    CHECK(!ok(1920, 1080, 3840, PixelFormat::BGRA));
}

TEST(frame_pool_recycles_and_outlives_its_owner) {
    FramePool::Lease survivor;
    {
        FramePool pool(1024, 2);
        auto a = pool.acquire();
        auto b = pool.acquire();
        REQUIRE(a && b);
        CHECK(!pool.acquire());
        uint8_t* address = a.data;
        a.storage.reset();
        auto c = pool.acquire();
        CHECK_EQ(c.data, address);
        survivor = std::move(b);
    }
    std::memset(survivor.data, 1, 1024);  // Still valid memory.
}

// ---------------------------------------------------------------------------------------------------------
// Pacing

namespace {

struct PacingResult {
    double spacingErrorMs = 0;  ///< Worst deviation of display spacing from nominal, after settling.
    double meanDelayMs = 0;     ///< Average time a frame was held after arriving.
    int late = 0;
};

/// Plays `seconds` of a 60 fps stream whose packets are delayed by jitter(), with a sender clock running fast.
template <class Jitter>
PacingResult simulatePacing(double driftPpm, Jitter jitter, double seconds = 40) {
    FramePacer pacer;
    constexpr int64_t kInterval = 16'666'667;
    const int64_t senderEpoch = 1'700'000'000LL * kNsPerSec;
    PacingResult result;
    int64_t lastDue = 0, lastArrival = 0;
    int settled = 0;
    double held = 0;
    for (int i = 0; i < static_cast<int>(seconds * 60); ++i) {
        const int64_t trueTime = 5 * kNsPerSec + i * kInterval;
        const auto senderTime = senderEpoch + static_cast<int64_t>(static_cast<double>(i * kInterval) * (1 + driftPpm * 1e-6));
        // Frames can be delayed but not reordered.
        const int64_t arrival = std::max(trueTime + msToNs(2 + jitter(i)), lastArrival + 1000);
        lastArrival = arrival;
        const int64_t due = pacer.schedule(senderTime / 100, arrival, kInterval);
        REQUIRE(due >= arrival);
        if (i > 600) {
            ++settled;
            held += nsToMs(due - arrival);
            result.spacingErrorMs = std::max(result.spacingErrorMs, std::fabs(nsToMs(due - lastDue) - nsToMs(kInterval)));
            if (due == arrival) ++result.late;
        }
        lastDue = due;
    }
    result.meanDelayMs = held / settled;
    return result;
}

}  // namespace

TEST(pacer_adds_almost_nothing_on_a_clean_network) {
    const auto r = simulatePacing(0, [](int) { return 0.0; });
    CHECK(r.meanDelayMs < 1.5);
    CHECK(r.spacingErrorMs < 0.2);
}

TEST(pacer_evens_out_jitter) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> d(0, 12);
    const auto r = simulatePacing(0, [&](int) { return d(rng); });
    CHECK(r.meanDelayMs < 12);
    CHECK(r.late < 1800 * 6 / 100);        // Sized for the 95th percentile.
    CHECK(r.spacingErrorMs < 3);           // Input spacing is off by up to 12 ms.
}

TEST(pacer_follows_clock_drift) {
    std::mt19937 rng(9);
    std::uniform_real_distribution<double> d(0, 5);
    for (double ppm : {-200.0, 200.0}) {
        const auto r = simulatePacing(ppm, [&](int) { return d(rng); }, 60);
        CHECK(r.meanDelayMs < 9);
        CHECK(r.spacingErrorMs < 3);
    }
}

TEST(pacer_never_holds_frames_longer_than_its_limit) {
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> d(0, 400);
    const auto r = simulatePacing(0, [&](int) { return d(rng); });
    CHECK(r.meanDelayMs < 85);
}

TEST(pacer_handles_missing_and_discontinuous_timestamps) {
    FramePacer p;
    CHECK_EQ(p.schedule(kTimestampUndefined, 123, 1), int64_t{123});
    CHECK_EQ(p.schedule(0, 124, 1), int64_t{124});
    CHECK_EQ(p.schedule(INT64_MAX - 1, 125, 1), int64_t{125});
    int64_t now = kNsPerSec, ts = 10'000'000'000;
    for (int i = 0; i < 100; ++i) p.schedule(ts += 166'667, now += 16'666'700, 16'666'667);
    CHECK_EQ(p.schedule(ts - 50'000'000, now += 16'666'700, 16'666'667), now);   // Jumped back.
    CHECK_EQ(p.schedule(ts + 90'000'000'000, now += 16'666'700, 16'666'667), now);  // Jumped far ahead.
}

// ---------------------------------------------------------------------------------------------------------
// Frame rates that are not what they are said to be

namespace {

struct Played {
    double unevenMs = 0;  ///< By how much the spacing of the frames differs from that with which they were made: 95%.
    FrameRateCheck::Result result;
};

/// Plays 30 seconds of a source with stamps and a network that are a little irregular, as the player does.
Played play(FrameRate declared, const std::function<double(std::mt19937&)>& stepMs) {
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> network(0, 4), stamping(-0.8, 0.8);
    FrameRateCheck check;
    FramePacer pacer;
    Played played;
    std::vector<double> uneven;
    double made = 0, previouslyMade = 0;
    int64_t lastArrival = 0, lastDue = 0;
    while (made < 30'000) {
        made += stepMs(rng);
        VideoFrame frame;
        frame.rate = declared;
        frame.timestamp100ns = (1'700'000'000LL * kNsPerSec + msToNs(made + stamping(rng))) / 100;
        frame.arrivalNs = lastArrival = std::max<int64_t>(5 * kNsPerSec + msToNs(made + 2 + network(rng)), lastArrival + 1000);
        played.result = check.add(frame);
        frame.rate = played.result.rate;
        frame.steady = played.result.steady;
        const int64_t due = pacer.schedule(frame);
        check.evaluate();
        if (made > 10'000) uneven.push_back(std::fabs(nsToMs(due - lastDue) - (made - previouslyMade)));
        lastDue = due;
        previouslyMade = made;
    }
    std::sort(uneven.begin(), uneven.end());
    played.unevenMs = uneven[uneven.size() * 95 / 100];
    return played;
}

}  // namespace

TEST(wrong_frame_rates_are_found_out) {
    for (const FrameRate declared : {FrameRate{30000, 1001}, {60, 1}, {50, 1}, {25, 1}}) {
        for (const int actual : {24, 25, 30, 50, 60, 90}) {
            const Played p = play(declared, [&](std::mt19937&) { return 1000.0 / actual; });
            CHECK(p.unevenMs < 0.3);
            CHECK(p.result.steady);
            // 30 frames per second are 60 with every other one missing, and nothing is wrong with that.
            const double beats = p.result.rate.hz() / actual;
            CHECK_NEAR(beats, std::round(beats), 0.01);
        }
        // Even if most of them never arrive.
        const Played p = play(declared, [](std::mt19937& rng) {
            double step = 0;
            do step += 1000.0 / 60;
            while (rng() % 3 != 0);
            return step;
        });
        CHECK(p.unevenMs < 0.3);
        CHECK_NEAR(p.result.rate.hz(), 60, 0.01);
    }
}

TEST(sources_without_a_frame_rate_are_shown_as_they_come) {
    // A game, say: between 45 and 71 frames per second.
    for (const FrameRate declared : {FrameRate{30000, 1001}, {60, 1}}) {
        const Played p = play(declared, [](std::mt19937& rng) { return std::uniform_real_distribution<double>(14, 22)(rng); });
        CHECK(p.unevenMs < 2);  // As far as the stamps are off.
        CHECK(!p.result.steady);
        CHECK_EQ(p.result.rate, declared);
    }
}

TEST(right_frame_rates_are_left_alone) {
    for (const FrameRate rate : {FrameRate{24000, 1001}, {25, 1}, {30000, 1001}, {60000, 1001}, {60, 1}, {47, 1}, {7, 1}}) {
        FrameRateCheck check;
        const auto step = static_cast<int64_t>(1e7 / rate.hz());
        int64_t stamp = 17'000'000'000'000'000;
        const auto send = [&](int64_t at, FieldMode field = FieldMode::Progressive) {
            VideoFrame frame;
            frame.rate = rate;
            frame.format.field = field;
            frame.timestamp100ns = at;
            CHECK_EQ(check.add(frame), (FrameRateCheck::Result{rate, true}));
            check.evaluate();
        };
        for (int i = 0; i < 300; ++i) send(stamp += step);
        stamp += 80'000'000;  // Nothing for eight seconds.
        for (int i = 0; i < 300; ++i) send(stamp += step);
        stamp -= 36'000'000'000;  // The clock was an hour fast.
        for (int i = 0; i < 300; ++i) send(stamp += step);
        for (int i = 0; i < 300; ++i) send(kTimestampUndefined);
        for (int i = 0; i < 300; ++i) {  // Fields come in pairs, the second with the time of the next first.
            send(stamp += step, FieldMode::Field0);
            send(stamp + step, FieldMode::Field1);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------
// Stereo detection

namespace {

struct Picture {
    std::vector<uint8_t> pixels;
    VideoFrame frame;
};

/// A UYVY frame drawn from a function of position within each eye, and of the eye.
template <class Shade>
Picture makePair(int width, int height, StereoLayout layout, Shade shade) {
    Picture p;
    p.pixels.assign(static_cast<std::size_t>(width * height * 2), 128);
    const int eyeW = layout == StereoLayout::SideBySide ? width / 2 : width;
    const int eyeH = layout == StereoLayout::TopBottom ? height / 2 : height;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int eye = (x >= eyeW || y >= eyeH) ? 1 : 0;
            const double luma = shade(static_cast<double>(x % eyeW) / eyeW, static_cast<double>(y % eyeH) / eyeH, eye);
            p.pixels[static_cast<std::size_t>((y * width + x) * 2 + 1)] = static_cast<uint8_t>(std::clamp(luma, 0.0, 255.0));
        }
    }
    p.frame.format = {PixelFormat::UYVY, width, height, width * 2, FieldMode::Progressive};
    p.frame.data = p.pixels.data();
    return p;
}

/// The same with everything at one depth. `disparity` is in pixels.
template <class Shade>
Picture makePicture(int width, int height, StereoLayout layout, int disparity, Shade shade) {
    const double shift = static_cast<double>(disparity) / (layout == StereoLayout::SideBySide ? width / 2 : width);
    return makePair(width, height, layout, [&](double u, double v, int eye) { return shade(u + eye * shift, v); });
}

/// What the detector says after looking at the picture for a few seconds.
StereoLayout detected(const Picture& p, StereoDetector& d) {
    const LumaThumbnail t = makeThumbnail(p.frame);
    for (int i = 0; i < 20; ++i) d.addFrame(t, p.frame.format.width, p.frame.format.height);
    return d.guess().layout;
}

StereoLayout detected(const Picture& p) {
    StereoDetector d;
    d.reset("CAMERA (Main)");
    return detected(p, d);
}

double scenery(double u, double v) {
    // Aperiodic detail at several scales, so that no part of it looks like any other part.
    return 120 + 40 * std::sin(17 * u + 5 * v * v) + 30 * std::sin(31 * v + 23 * u * u + 1) + 20 * std::sin(53 * u * v + 7 * u);
}

}  // namespace

TEST(stereo_is_found_in_the_picture) {
    for (StereoLayout layout : {StereoLayout::SideBySide, StereoLayout::TopBottom}) {
        const Picture p = makePicture(1920, 1080, layout, 24, scenery);
        const LumaThumbnail t = makeThumbnail(p.frame);
        StereoDetector d;
        d.reset("CAMERA (Main)");
        int frames = 0;
        while (d.guess().layout == StereoLayout::Mono && frames < 20) {
            d.addFrame(t, 1920, 1080);
            ++frames;
        }
        CHECK_EQ(d.guess().layout, layout);
        CHECK(frames >= 4);  // Never on a single frame.
        CHECK_EQ(d.guess().reason, ContentGuess::Reason::Picture);
    }
}

TEST(stereo_is_found_in_scenes_with_depth) {
    // Textured cards in front of a background, every one at a depth of its own: no single shift fits them all.
    struct Card {
        double x, y, width, height, depth, tone;
    };
    std::mt19937 rng(1);
    std::uniform_real_distribution<double> any(0, 1);
    for (int scene = 0; scene < 6; ++scene) {
        std::vector<Card> cards;
        for (int i = 1; i <= 9; ++i) cards.push_back({any(rng), any(rng), 0.05 + 0.25 * any(rng), 0.08 + 0.4 * any(rng), i / 9.0, 30 + 190 * any(rng)});
        const auto texture = [](double x, double y, double seed) {
            return 14 * std::sin((40 + seed) * x + 3 * y) + 12 * std::sin((50 + seed / 2) * y + 6 * x) + 8 * std::sin(25 * x + 31 * y + seed);
        };
        const auto draw = [&](double u, double v, int eye) {
            const auto shifted = [&](double depth) { return u + eye * 0.04 * (depth - 0.5); };
            double luma = 110 + 50 * std::sin(3 * shifted(0) + 1) * std::cos(2 * v) + texture(shifted(0), v, 5);
            for (const Card& c : cards) {
                const double x = shifted(c.depth);
                if (std::fabs(x - c.x) < c.width / 2 && std::fabs(v - c.y) < c.height / 2) luma = c.tone + texture(x, v, c.tone);
            }
            return luma * (eye ? 0.95 : 1);  // No two cameras are exactly alike.
        };
        for (StereoLayout layout : {StereoLayout::SideBySide, StereoLayout::TopBottom}) {
            CHECK_EQ(detected(makePair(1920, 1080, layout, draw)), layout);
        }
        CHECK_EQ(detected(makePair(1920, 1080, StereoLayout::Mono, draw)), StereoLayout::Mono);
    }
    // Clean graphics, hardly in front of the screen.
    CHECK_EQ(detected(makePair(1920, 1080, StereoLayout::SideBySide, [](double u, double v, int eye) {
        const double r = std::hypot((u + eye * 0.005 - 0.45) * 16 / 9, v - 0.4);
        return r < 0.1 ? 200 - 300 * r : 16;
    })), StereoLayout::SideBySide);
}

TEST(stereo_survives_pictures_that_cannot_tell) {
    StereoDetector d;
    d.reset("CAMERA (Main)");
    CHECK_EQ(detected(makePicture(1920, 1080, StereoLayout::SideBySide, 24, scenery), d), StereoLayout::SideBySide);
    CHECK_EQ(detected(makePicture(1920, 1080, StereoLayout::Mono, 0, [](double, double) { return 16.0; }), d), StereoLayout::SideBySide);
    // The same caption for both eyes.
    CHECK_EQ(detected(makePicture(1920, 1080, StereoLayout::SideBySide, 0, scenery), d), StereoLayout::SideBySide);
    CHECK_EQ(detected(makePicture(1920, 1080, StereoLayout::Mono, 0, scenery), d), StereoLayout::Mono);
}

TEST(ordinary_pictures_are_not_called_stereo) {
    const auto check = [](const Picture& p) { CHECK_EQ(detected(p), StereoLayout::Mono); };
    check(makePicture(1920, 1080, StereoLayout::Mono, 0, scenery));
    check(makePicture(1920, 1080, StereoLayout::Mono, 0, [](double, double) { return 90.0; }));
    check(makePicture(1920, 1080, StereoLayout::Mono, 0, [](double u, double v) { return 60 + 100 * u + 40 * v; }));
    std::mt19937 rng(3);
    std::uniform_int_distribution<int> noise(16, 235);
    check(makePicture(1920, 1080, StereoLayout::Mono, 0, [&](double, double) { return static_cast<double>(noise(rng)); }));
    std::vector<uint8_t> bars(testPatternBytes(TestPattern::Motion));
    drawTestPattern(TestPattern::Motion, 10, bars.data());
    Picture p;
    p.frame.format = testPatternFormat(TestPattern::Motion);
    p.frame.data = bars.data();
    check(p);
}

TEST(test_charts_are_not_called_stereo) {
    // What sources send when they have nothing to send. The halves of all of these have the same outlines.
    const auto check = [](const char* name, auto shade) {
        const StereoLayout layout = detected(makePicture(1920, 1080, StereoLayout::Mono, 0, shade));
        if (layout != StereoLayout::Mono) std::printf("    %s: %s\n", name, toString(layout));
        CHECK_EQ(layout, StereoLayout::Mono);
    };
    static constexpr int kBars[] = {235, 219, 188, 173, 78, 63, 32, 16};
    const auto bar = [](double u) { return static_cast<double>(kBars[static_cast<int>(u * 8)]); };
    const auto ramp = [](double x) { return 16 + 219 * x; };
    const auto line = [](double x, int n) { return std::fmod(x * n + 0.05, 1.0) < 0.1; };
    check("bars", [&](double u, double) { return bar(u); });
    check("bars with a caption", [&](double u, double v) { return v < 0.7 ? bar(u) : scenery(u, v); });
    check("bars across", [&](double, double v) { return bar(v); });
    check("ramp", [&](double u, double) { return ramp(u); });
    check("ramp down", [&](double, double v) { return ramp(v); });
    check("crosshatch", [&](double u, double v) { return line(u, 16) || line(v, 9) ? 235.0 : 16.0; });
    check("crosshatch, other spacing", [&](double u, double v) { return line(u, 16) || line(v, 8) ? 235.0 : 16.0; });
    check("vertical lines", [&](double u, double) { return line(u, 16) ? 235.0 : 16.0; });
    check("checkerboard", [&](double u, double v) { return (static_cast<int>(u * 16) + static_cast<int>(v * 9)) % 2 ? 235.0 : 16.0; });
    check("crosshatch and circle", [&](double u, double v) {
        const double r = std::hypot((u - 0.5) * 16 / 9, v - 0.5);
        return r > 0.43 && r < 0.45 ? 235.0 : line(u, 16) || line(v, 9) ? 180.0 : 60.0;
    });
    check("horizon", [&](double u, double v) { return (v < 0.4 ? 190 : 70) + 6 * std::sin(400 * u * v + 90 * v); });
    check("flag", [&](double, double v) { return v < 1.0 / 3 ? 20.0 : v < 2.0 / 3 ? 90.0 : 200.0; });
}

TEST(built_in_stereo_pattern_is_recognised) {
    std::vector<uint8_t> pixels(testPatternBytes(TestPattern::Stereo));
    drawTestPattern(TestPattern::Stereo, 10, pixels.data());
    VideoFrame f;
    f.format = testPatternFormat(TestPattern::Stereo);
    f.data = pixels.data();
    CHECK(halvesLikeness(makeThumbnail(f), StereoLayout::SideBySide) > 0.72f);
}

TEST(source_names_are_read_as_whole_words) {
    CHECK_EQ(guessFromName("RIG (Stage SBS)").layout, StereoLayout::SideBySide);
    CHECK_EQ(guessFromName("RIG (stage-half_sbs)").layout, StereoLayout::SideBySide);
    CHECK_EQ(guessFromName("RIG (Side-by-Side)").layout, StereoLayout::SideBySide);
    CHECK_EQ(guessFromName("RIG (3D OU)").layout, StereoLayout::TopBottom);
    CHECK_EQ(guessFromName("RIG (Top/Bottom)").layout, StereoLayout::TopBottom);
    CHECK_EQ(guessFromName("STUDIO OUTPUT (TBird)").layout, StereoLayout::Mono);
    CHECK_EQ(guessFromName("CAM_VR180_SBS").projection, Projection::Vr180);
    CHECK_EQ(guessFromName("Tour (360 VR)").projection, Projection::Vr360);
    CHECK_EQ(guessFromName("XBOX 360").projection, Projection::Flat);
    CHECK_EQ(guessFromName("").reason, ContentGuess::Reason::None);
}

TEST(eye_aspect_distinguishes_full_from_squeezed) {
    CHECK_NEAR(eyeAspectRatio(3840, 1080, 0, StereoLayout::SideBySide), 16.0 / 9, 1e-3);
    CHECK_NEAR(eyeAspectRatio(1920, 1080, 0, StereoLayout::SideBySide), 16.0 / 9, 1e-3);
    CHECK_NEAR(eyeAspectRatio(1920, 2160, 0, StereoLayout::TopBottom), 16.0 / 9, 1e-3);
    CHECK_NEAR(eyeAspectRatio(1920, 1080, 0, StereoLayout::TopBottom), 16.0 / 9, 1e-3);
    CHECK_NEAR(eyeAspectRatio(720, 576, 16.0f / 9, StereoLayout::Mono), 16.0 / 9, 1e-3);
    CHECK_NEAR(eyeAspectRatio(0, 0, 0, StereoLayout::Mono), 16.0 / 9, 1e-3);
    CHECK_NEAR(eyeAspectRatio(3840, 48, 0, StereoLayout::Mono), 80, 1e-3);  // A strip of LEDs.
    CHECK_NEAR(eyeAspectRatio(16384, 1, 0, StereoLayout::Mono), 200, 1e-3);
    CHECK_NEAR(eyeAspectRatio(1, 16384, 0, StereoLayout::Mono), 1.0 / 200, 1e-6);
}

#include <cmath>
#include <cstring>
#include <random>
#include <vector>

#include "core/base/clock.h"
#include "core/video/color.h"
#include "core/video/color_math.h"
#include "core/video/frame_pacer.h"
#include "core/video/frame_pool.h"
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
        for (int width : {2, 64, 1366, 1920, 1921, kMaxFrameDimension}) {
            const int stride = tightStride(pixel, width);
            CHECK(describePlanes({pixel, width, 8, stride, FieldMode::Progressive}).has_value());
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
// Stereo detection

namespace {

struct Picture {
    std::vector<uint8_t> pixels;
    VideoFrame frame;
};

/// A UYVY frame drawn from a function of position within each eye.
template <class Shade>
Picture makePicture(int width, int height, StereoLayout layout, int disparity, Shade shade) {
    Picture p;
    p.pixels.assign(static_cast<std::size_t>(width * height * 2), 128);
    const int eyeW = layout == StereoLayout::SideBySide ? width / 2 : width;
    const int eyeH = layout == StereoLayout::TopBottom ? height / 2 : height;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int eye = (x >= eyeW || y >= eyeH) ? 1 : 0;
            const double u = static_cast<double>(x % eyeW + (eye ? disparity : 0)) / eyeW;
            const double v = static_cast<double>(y % eyeH) / eyeH;
            p.pixels[static_cast<std::size_t>((y * width + x) * 2 + 1)] = static_cast<uint8_t>(shade(u, v));
        }
    }
    p.frame.format = {PixelFormat::UYVY, width, height, width * 2, FieldMode::Progressive};
    p.frame.data = p.pixels.data();
    return p;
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

TEST(ordinary_pictures_are_not_called_stereo) {
    const auto check = [](const Picture& p) {
        const LumaThumbnail t = makeThumbnail(p.frame);
        StereoDetector d;
        d.reset("CAMERA (Main)");
        for (int i = 0; i < 40; ++i) d.addFrame(t, p.frame.format.width, p.frame.format.height);
        CHECK_EQ(d.guess().layout, StereoLayout::Mono);
    };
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

TEST(built_in_stereo_pattern_is_recognised) {
    std::vector<uint8_t> pixels(testPatternBytes(TestPattern::Stereo));
    drawTestPattern(TestPattern::Stereo, 10, pixels.data());
    VideoFrame f;
    f.format = testPatternFormat(TestPattern::Stereo);
    f.data = pixels.data();
    CHECK(halvesSimilarity(makeThumbnail(f), StereoLayout::SideBySide) > 0.72f);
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
}

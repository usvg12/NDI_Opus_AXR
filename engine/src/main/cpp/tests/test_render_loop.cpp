#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/base/checked_file.h"
#include "core/base/clock.h"
#include "core/render/render_loop.h"
#include "tests/gpu_harness.h"
#include "tests/headless_window.h"
#include "tests/testing.h"

using namespace lp;
using namespace std::chrono_literals;
using lptest::TestFrame;
using FakeWindow = lptest::HeadlessWindow;

namespace {

/// Counts how many frames are being held, to catch any that are leaked.
struct CountedStorage final : FrameStorage {
    explicit CountedStorage(std::atomic<int>& c) : count(c) { ++count; }
    ~CountedStorage() override { --count; }
    std::atomic<int>& count;
};

std::shared_ptr<GpuPool> devices(const std::string& pipelineCachePath = {}) {
    return std::make_shared<GpuPool>(Gpu::Options{pipelineCachePath, /*validation=*/true});
}

struct Fixture {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<RenderLoop::ShownFrame> shown;
    std::atomic<int> framesHeld{0};
    std::atomic<int> gpusUsed{0};
    std::function<void(Gpu&)> tamper;
    std::vector<uint8_t> pixels;
    std::unique_ptr<RenderLoop> loop;
    uint64_t sequence = 0;

    explicit Fixture(std::function<void(Gpu&)> tamperWith = {}, std::shared_ptr<GpuPool> gpus = devices())
        : tamper(std::move(tamperWith)) {
        lptest::GpuHarness::get();  // Skips the test if there is no Vulkan at all.
        RenderLoop::Config config;
        config.gpus = std::move(gpus);
        config.onShown = [this](const RenderLoop::ShownFrame& f) {
            std::lock_guard lock(mutex);
            shown.push_back(f);
            changed.notify_all();
        };
        config.onGpu = [this](Gpu& gpu) {
            ++gpusUsed;
            if (tamper) tamper(gpu);
        };
        loop = std::make_unique<RenderLoop>(config);
    }

    VideoFrame frame(int width = 320, int height = 180, PixelFormat pixel = PixelFormat::UYVY, FieldMode field = FieldMode::Progressive) {
        VideoFrame f;
        const int perPixel = pixel == PixelFormat::BGRA ? 4 : 2;
        f.format = {pixel, width, height, width * perPixel, field};
        f.planes = *describePlanes(f.format);
        std::size_t bytes = 0;
        for (int i = 0; i < f.planes.count; ++i) {
            const auto& p = f.planes.plane[static_cast<std::size_t>(i)];
            bytes = std::max(bytes, p.offset + p.sizeBytes());
        }
        // Every frame points at the same grey pixels: only the plumbing is being tested here.
        if (pixels.size() < bytes) {
            REQUIRE(framesHeld == 0 || pixels.empty());
            pixels.assign(std::max<std::size_t>(bytes, 4 << 20), 128);
        }
        f.data = pixels.data();
        f.rate = {60, 1};
        f.arrivalNs = nowNs();
        f.sequence = ++sequence;
        f.storage = std::make_unique<CountedStorage>(framesHeld);
        return f;
    }

    bool waitForShown(std::size_t count, std::chrono::milliseconds limit = 5s) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, limit, [&] { return shown.size() >= count; });
    }
    std::size_t shownCount() {
        std::lock_guard lock(mutex);
        return shown.size();
    }
    RenderLoop::ShownFrame last() {
        std::lock_guard lock(mutex);
        return shown.back();
    }
};

/// Waits for something that another thread will do soon. Compiling shaders takes a software GPU a while.
bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds limit = 5s) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

struct NoValidationErrors {
    const int before = Gpu::validationErrors();
    ~NoValidationErrors() { CHECK_EQ(Gpu::validationErrors(), before); }
};

}  // namespace

// ---------------------------------------------------------------------------------------------------------
// Kind of surface

TEST(surfaces_suit_the_picture) {
    constexpr VkFormat kTen = VK_FORMAT_A2B10G10R10_UNORM_PACK32, kEight = VK_FORMAT_R8G8B8A8_UNORM, kSwapped = VK_FORMAT_B8G8R8A8_UNORM;
    constexpr VkColorSpaceKHR kSrgb = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, kP3 = VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT,
                              kPq = VK_COLOR_SPACE_HDR10_ST2084_EXT, kHlg = VK_COLOR_SPACE_HDR10_HLG_EXT;
    struct Expected {
        VkFormat format;
        VkColorSpaceKHR space;
        SurfaceEncoding encoding;
        int bits;
    };
    const auto check = [](const char* what, const std::vector<VkSurfaceFormatKHR>& offered, bool colorSpaces, const SurfaceTarget::Wish& wish, const Expected& expected) {
        const auto choice = SurfaceTarget::choose(offered, colorSpaces, wish);
        const bool right = choice.surface.format == expected.format && choice.surface.colorSpace == expected.space &&
                           choice.encoding == expected.encoding && choice.bits == expected.bits;
        if (!right) std::printf("    %s: format %d, space %d, %s, %d bits\n", what, choice.surface.format, choice.surface.colorSpace, toString(choice.encoding), choice.bits);
        CHECK(right);
    };
    SurfaceTarget::Wish sdr, cutout, wide, wideCutout, pq, hlg, hdrCutout;
    cutout.alpha = wideCutout.alpha = hdrCutout.alpha = true;
    wide.primaries = wideCutout.primaries = pq.primaries = hlg.primaries = hdrCutout.primaries = Primaries::Bt2020;
    pq.transfer = hdrCutout.transfer = Transfer::Pq;
    hlg.transfer = Transfer::Hlg;

    // A headset or phone with everything, in no particular order.
    const std::vector<VkSurfaceFormatKHR> all = {{kSwapped, kSrgb}, {kEight, kSrgb}, {kEight, kP3}, {kEight, kPq}, {kTen, kHlg}, {kTen, kPq}, {kTen, kP3}, {kTen, kSrgb}};
    check("SDR", all, true, sdr, {kTen, kSrgb, SurfaceEncoding::Srgb, 10});
    check("cut-out", all, true, cutout, {kEight, kSrgb, SurfaceEncoding::Srgb, 8});  // Two bits of alpha are too few.
    check("wide gamut", all, true, wide, {kTen, kP3, SurfaceEncoding::DisplayP3, 10});
    check("wide gamut cut-out", all, true, wideCutout, {kEight, kP3, SurfaceEncoding::DisplayP3, 8});
    check("PQ", all, true, pq, {kTen, kPq, SurfaceEncoding::Hdr10, 10});
    check("HLG", all, true, hlg, {kTen, kHlg, SurfaceEncoding::Hlg, 10});
    check("HDR cut-out", all, true, hdrCutout, {kEight, kP3, SurfaceEncoding::DisplayP3, 8});  // Tone mapped.

    // PQ, but not HLG.
    check("HLG as PQ", {{kEight, kSrgb}, {kTen, kPq}}, true, hlg, {kTen, kPq, SurfaceEncoding::Hdr10, 10});
    // HDR with eight bits would show bands, and without the extension the names of the colour spaces mean nothing.
    check("PQ in eight bits", {{kEight, kSrgb}, {kEight, kPq}}, true, pq, {kEight, kSrgb, SurfaceEncoding::Srgb, 8});
    check("no colour spaces", all, false, pq, {kTen, kSrgb, SurfaceEncoding::Srgb, 10});
    // The plainest devices.
    check("PQ without HDR", {{kEight, kSrgb}}, true, pq, {kEight, kSrgb, SurfaceEncoding::Srgb, 8});
    check("other order", {{kSwapped, kSrgb}}, true, sdr, {kSwapped, kSrgb, SurfaceEncoding::Srgb, 8});
    check("something else", {{VK_FORMAT_R5G6B5_UNORM_PACK16, kSrgb}}, true, sdr, {VK_FORMAT_R5G6B5_UNORM_PACK16, kSrgb, SurfaceEncoding::Srgb, 8});
}

// ---------------------------------------------------------------------------------------------------------
// Output size

TEST(sizer_leaves_a_good_fit_alone) {
    OutputSizer s;
    CHECK((s.update({1920, 1080}, {}, 1, 1, 0) == EyeSize{1920, 1080}));          // Nothing known about the view.
    CHECK((OutputSizer().update({1920, 1080}, {1700, 956}, 1, 1, 0) == EyeSize{1920, 1080}));
    CHECK((OutputSizer().update({1920, 1080}, {1960, 1100}, 1, 1, 0) == EyeSize{1920, 1080}));
}

TEST(sizer_follows_the_view) {
    const EyeSize small = OutputSizer().update({3840, 2160}, {1200, 675}, 1, 1, 0);
    CHECK(small.width >= 1200 * 1.1 && small.width <= 1200 * 1.6);
    CHECK_NEAR(static_cast<double>(small.width) / small.height, 16.0 / 9, 0.01);
    const EyeSize large = OutputSizer().update({1280, 720}, {2400, 1350}, 1, 1, 0);
    CHECK_EQ(large.width, 2560);  // No more than twice the source.
    // Half-width stereo: each axis gets what it needs.
    const EyeSize squeezed = OutputSizer().update({960, 1080}, {1900, 1069}, 2, 1, 0);
    CHECK_EQ(squeezed.width, 1920);
    CHECK_EQ(squeezed.height, 1080);
}

TEST(sizer_matches_a_flat_display_exactly) {
    OutputSizer s;
    int64_t now = kNsPerSec;
    CHECK((s.update({1920, 1080}, {1701, 957}, 1, 1, now, true) == EyeSize{1701, 957}));
    CHECK((OutputSizer().update({640, 360}, {2560, 1440}, 1, 1, now, true) == EyeSize{2560, 1440}));
    CHECK((OutputSizer().update({1920, 1080}, {}, 1, 1, now, true) == EyeSize{1920, 1080}));
    // However small the difference, once the window keeps still.
    CHECK((s.update({1920, 1080}, {1703, 958}, 1, 1, now, true) == EyeSize{1701, 957}));
    CHECK((s.update({1920, 1080}, {1703, 958}, 1, 1, now + OutputSizer::kSettleNs, true) == EyeSize{1703, 958}));
    // Moving to a headset and back means new buffers anyway.
    CHECK((s.update({1920, 1080}, {1703, 958}, 1, 1, now, false) == EyeSize{1920, 1080}));
    CHECK((s.update({1920, 1080}, {1703, 958}, 1, 1, now, true) == EyeSize{1703, 958}));
    s.setLimits({1024, 1024, 8'000'000});
    s.restart();
    const EyeSize limited = s.update({1920, 1080}, {1703, 958}, 1, 1, now, true);
    CHECK_EQ(limited.width, 1024);
    CHECK_NEAR(static_cast<double>(limited.width) / limited.height, 1703.0 / 958, 0.01);
}

TEST(sizer_takes_the_right_size_at_once_for_a_new_surface) {
    OutputSizer s;
    s.update({3840, 2160}, {1200, 675}, 1, 1, 0);
    CHECK(s.update({3840, 2160}, {3300, 1856}, 1, 1, 1).width < 2000);
    s.restart();
    CHECK_EQ(s.update({3840, 2160}, {3300, 1856}, 1, 1, 2).width, 3840);
    CHECK_EQ(s.pendingUntilNs(), 0);
}

TEST(sizer_respects_limits) {
    OutputSizer s;
    s.setLimits({4096, 4096, 8'000'000});
    const EyeSize e = s.update({3840, 2160}, {3500, 1970}, 2, 1, 0);
    CHECK(e.width * 2 <= 4096);
    CHECK(static_cast<int64_t>(e.width) * 2 * e.height <= 8'000'000);
    CHECK_NEAR(static_cast<double>(e.width) / e.height, 16.0 / 9, 0.01);
}

TEST(sizer_waits_for_the_view_to_settle) {
    OutputSizer s;
    int64_t now = kNsPerSec;
    const EyeSize first = s.update({3840, 2160}, {1200, 675}, 1, 1, now);
    // Someone is resizing the screen: the size must not chase them.
    for (int i = 0; i < 20; ++i) {
        now += 100 * kNsPerMs;
        CHECK((s.update({3840, 2160}, {1300 + i * 100, (1300 + i * 100) * 9 / 16}, 1, 1, now) == first) || i > 2);
    }
    const EyeSize view = {3200, 1800};
    for (int i = 0; i < 10; ++i) s.update({3840, 2160}, view, 1, 1, now += 100 * kNsPerMs);
    CHECK((s.update({3840, 2160}, view, 1, 1, now) == EyeSize{3840, 2160}));
    CHECK_EQ(s.pendingUntilNs(), 0);
    // Small movements afterwards change nothing at all.
    for (int i = 0; i < 50; ++i) {
        const int w = 3100 + (i % 7) * 30;
        CHECK((s.update({3840, 2160}, {w, w * 9 / 16}, 1, 1, now += 100 * kNsPerMs) == EyeSize{3840, 2160}));
    }
    // A new source is adopted at once.
    CHECK((s.update({1280, 720}, {}, 1, 1, now) == EyeSize{1280, 720}));
}

// ---------------------------------------------------------------------------------------------------------
// The loop

TEST(loop_shows_frames_quickly) {
    NoValidationErrors guard;
    Fixture f;
    auto window = std::make_shared<FakeWindow>();
    f.loop->setWindow(window);
    f.loop->submit(f.frame());
    REQUIRE(f.waitForShown(1));
    for (int i = 0; i < 60; ++i) {
        const std::size_t before = f.shownCount();
        f.loop->submit(f.frame());
        REQUIRE(f.waitForShown(before + 1));
    }
    const RenderStats s = f.loop->stats();
    CHECK_EQ(s.shown, 61);
    CHECK_EQ(s.superseded, 0);
    CHECK_EQ(s.width, 320);
    CHECK(s.latencyMs.p50 < 20);  // On a software renderer.
    CHECK(s.latencyMs.p50 > 0);
    CHECK_EQ(s.recoveries, 0);
    CHECK_EQ(window->frameRate.load(), 60.0f);
    CHECK_EQ(f.framesHeld.load(), 0);
    CHECK(!s.device.empty());
}

TEST(loop_tells_the_display_no_rate_that_is_not_true) {
    Fixture f;
    auto window = std::make_shared<FakeWindow>();
    f.loop->setWindow(window);
    const auto hintFor = [&](FrameRate rate, bool steady, FieldMode field = FieldMode::Progressive) {
        VideoFrame frame = f.frame(320, 180, PixelFormat::UYVY, field);
        frame.rate = rate;
        frame.steady = steady;
        const std::size_t before = f.shownCount();
        f.loop->submit(std::move(frame));
        REQUIRE(f.waitForShown(before + 1));
        return static_cast<double>(window->frameRate.load());
    };
    CHECK_NEAR(hintFor({50, 1}, true), 50, 0.01);
    CHECK_NEAR(hintFor({30000, 1001}, false), 0, 0.01);  // 0: whatever the system thinks best.
    CHECK_NEAR(hintFor({25, 1}, true, FieldMode::Field0), 50, 0.01);
    CHECK_NEAR(hintFor({0, 0}, true), 0, 0.01);
}

TEST(loop_draws_only_the_newest_of_a_burst) {
    Fixture f;
    // Without a window nothing can be shown, and only one frame may be kept.
    for (int i = 0; i < 20; ++i) f.loop->submit(f.frame());
    CHECK_EQ(f.framesHeld.load(), 1);
    f.loop->setWindow(std::make_shared<FakeWindow>());
    REQUIRE(f.waitForShown(1));
    CHECK_EQ(f.last().sequence, 20u);
    std::this_thread::sleep_for(50ms);
    CHECK_EQ(f.shownCount(), 1u);
    CHECK_EQ(f.loop->stats().superseded, 19);
    CHECK_EQ(f.framesHeld.load(), 0);
}

TEST(loop_keeps_time_in_smooth_mode) {
    Fixture f;
    f.loop->setWindow(std::make_shared<FakeWindow>());
    f.loop->submit(f.frame());
    REQUIRE(f.waitForShown(1));
    const int64_t start = nowNs() + 40 * kNsPerMs;
    for (int i = 0; i < 5; ++i) f.loop->submit(f.frame(), start + i * 30 * kNsPerMs);
    REQUIRE(f.waitForShown(6));
    std::lock_guard lock(f.mutex);
    for (std::size_t i = 1; i < 6; ++i) {
        CHECK_EQ(f.shown[i].sequence, static_cast<uint64_t>(i + 1));
        CHECK(f.shown[i].presentedNs >= f.shown[i].dueNs - kNsPerMs);
        CHECK(f.shown[i].presentedNs < f.shown[i].dueNs + 25 * kNsPerMs);
    }
}

TEST(loop_bounds_the_smooth_queue) {
    Fixture f;
    f.loop->setWindow(std::make_shared<FakeWindow>());
    const int64_t later = nowNs() + 300 * kNsPerMs;
    for (int i = 0; i < 50; ++i) f.loop->submit(f.frame(), later + i);
    CHECK(f.framesHeld.load() <= 8);
    REQUIRE(f.waitForShown(1));
    CHECK_EQ(f.last().sequence, 50u);
}

TEST(loop_uses_every_field_but_shows_the_newest) {
    NoValidationErrors guard;
    Fixture f;
    f.loop->setWindow(std::make_shared<FakeWindow>());
    for (int i = 0; i < 40; ++i) {
        f.loop->submit(f.frame(320, 90, PixelFormat::UYVY, i % 2 ? FieldMode::Field1 : FieldMode::Field0));
        if (i % 2) std::this_thread::sleep_for(5ms);
    }
    REQUIRE(f.waitForShown(1));
    std::this_thread::sleep_for(50ms);
    CHECK_EQ(f.last().sequence, 40u);
    CHECK_EQ(f.loop->stats().height, 180);
    CHECK_EQ(f.framesHeld.load(), 0);
}

TEST(loop_redraws_when_settings_change) {
    NoValidationErrors guard;
    Fixture f;
    f.loop->setWindow(std::make_shared<FakeWindow>());
    f.loop->submit(f.frame(1280, 720));
    REQUIRE(f.waitForShown(1));
    CHECK_EQ(f.loop->stats().width, 1280);
    f.loop->setViewSize({500, 281});  // The screen is small: fewer pixels will look better.
    std::this_thread::sleep_for(300ms);
    CHECK_EQ(f.loop->stats().width, 1280);
    CHECK(eventually([&] { return f.loop->stats().width == 640; }));
    RenderOptions options;
    options.picture.layout = StereoLayout::SideBySide;
    f.loop->setOptions(options);
    CHECK(eventually([&] { return f.loop->stats().width >= 1000; }));  // Each eye now needs that many.
    options.picture.singleEye = true;
    f.loop->setOptions(options);
    CHECK(eventually([&] { return f.loop->stats().width == 640; }));
    CHECK_EQ(f.shownCount(), 1u);          // Redrawing is not a new frame.
    f.loop->clear();
    CHECK(eventually([&] { return f.loop->stats().width == 0; }));
    f.loop->submit(f.frame(640, 360));
    REQUIRE(f.waitForShown(2));
}

TEST(loop_lets_go_of_a_window_before_returning) {
    NoValidationErrors guard;
    std::atomic<int> alive{0};
    Fixture f;
    std::atomic<bool> stop{false};
    std::thread sender([&] {
        while (!stop) {
            f.loop->submit(f.frame());
            std::this_thread::sleep_for(1ms);
        }
    });
    for (int i = 0; i < 25; ++i) {
        f.loop->setWindow(std::make_shared<FakeWindow>(&alive));
        CHECK_EQ(alive.load(), 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 7 * 5));
        if (i % 2) {
            f.loop->setWindow(nullptr);
            CHECK_EQ(alive.load(), 0);
        }
    }
    stop = true;
    sender.join();
    const std::size_t before = f.shownCount();
    f.loop->setWindow(std::make_shared<FakeWindow>(&alive));
    f.loop->submit(f.frame());
    CHECK(f.waitForShown(before + 1));
    CHECK_EQ(f.loop->stats().recoveries, 0);
    f.loop.reset();
    CHECK_EQ(alive.load(), 0);
    CHECK_EQ(f.framesHeld.load(), 0);
}

TEST(loop_does_not_mind_others_coming_and_going) {
    NoValidationErrors guard;
    // Large enough to be copied by several threads.
    const auto picture = [](Fixture& f) { return f.frame(1920, 1080, PixelFormat::P216); };
    const auto gpus = devices();
    Fixture lasting({}, gpus);
    lasting.loop->setWindow(std::make_shared<FakeWindow>());
    std::atomic<bool> stop{false};
    std::thread sender([&] {
        while (!stop) {
            lasting.loop->submit(picture(lasting));
            std::this_thread::sleep_for(1ms);
        }
    });
    CHECK(lasting.waitForShown(1, 20s));
    for (int i = 0; i < 12; ++i) {
        Fixture brief({}, i % 2 ? gpus : devices());
        brief.loop->setWindow(std::make_shared<FakeWindow>());
        for (int k = 0; k <= i % 4; ++k) brief.loop->submit(picture(brief));
        if (i % 3) CHECK(brief.waitForShown(1, 20s));
        const std::size_t before = lasting.shownCount();
        brief.loop.reset();  // In the middle of what the other one is drawing, half of the time with its device.
        CHECK(lasting.waitForShown(before + 3, 20s));
        CHECK_EQ(brief.framesHeld.load(), 0);
    }
    stop = true;
    sender.join();
    CHECK_EQ(lasting.loop->stats().recoveries, 0);
    CHECK_EQ(lasting.gpusUsed.load(), 1);
}

TEST(loop_hands_its_device_on_to_the_next) {
    NoValidationErrors guard;
    const auto gpus = devices();
    std::vector<VkDevice> used;
    {
        Fixture lasting({}, gpus);
        lasting.loop->setWindow(std::make_shared<FakeWindow>());
        lasting.loop->submit(lasting.frame());
        REQUIRE(lasting.waitForShown(1));
        for (const PixelFormat pixel : {PixelFormat::UYVY, PixelFormat::P216, PixelFormat::BGRA}) {
            Fixture brief([&](Gpu& gpu) { used.push_back(gpu.device); }, gpus);
            brief.loop->setWindow(std::make_shared<FakeWindow>());
            brief.loop->submit(brief.frame(640, 360, pixel));
            CHECK(brief.waitForShown(1));
            CHECK_EQ(gpus->spare(), 0u);
            brief.loop.reset();
            CHECK_EQ(gpus->spare(), 1u);
        }
        CHECK_EQ(used.size(), 3u);
        CHECK(std::all_of(used.begin(), used.end(), [&](VkDevice d) { return d == used.front(); }));
        lasting.loop->submit(lasting.frame());
        CHECK(lasting.waitForShown(2));
    }
    CHECK_EQ(gpus->spare(), 0u);  // When nobody draws any more, there is no reason to keep any.
}

TEST(loop_survives_any_stream_of_formats_and_settings) {
    NoValidationErrors guard;
    Fixture f;
    f.loop->setWindow(std::make_shared<FakeWindow>());
    std::mt19937 rng(3);
    f.frame(1920, 1080, PixelFormat::P216);  // Sizes the shared pixels.
    const PixelFormat formats[] = {PixelFormat::UYVY, PixelFormat::P216, PixelFormat::PA16, PixelFormat::BGRA};
    for (int i = 0; i < 150; ++i) {
        const int w = 2 * static_cast<int>(8 + rng() % 400), h = 2 * static_cast<int>(8 + rng() % 300);
        VideoFrame frame = f.frame(w, h, formats[rng() % 4], static_cast<FieldMode>(rng() % 4));
        frame.color.transfer = static_cast<Transfer>(rng() % 3);
        f.loop->submit(std::move(frame), rng() % 3 ? 0 : nowNs() + static_cast<int64_t>(rng() % 10) * kNsPerMs);
        if (rng() % 4 == 0) {
            RenderOptions o;
            o.picture.layout = static_cast<StereoLayout>(rng() % 3);
            o.picture.key = rng() % 2;
            o.picture.swapEyes = rng() % 2;
            o.picture.sharpness = static_cast<float>(rng() % 10) / 10;
            f.loop->setOptions(o);
        }
        if (rng() % 6 == 0) f.loop->setViewSize({static_cast<int>(rng() % 3000), static_cast<int>(rng() % 2000)});
        if (rng() % 20 == 0) f.loop->clear();
        std::this_thread::sleep_for(std::chrono::microseconds(rng() % 6000));
    }
    const std::size_t before = f.shownCount();
    f.loop->submit(f.frame());
    CHECK(f.waitForShown(before + 1));
    CHECK_EQ(f.loop->stats().recoveries, 0);
}

// ---------------------------------------------------------------------------------------------------------
// When things break

namespace {
std::atomic<int> gLoseDeviceIn{-1};
std::atomic<int> gOutOfDate{0};
std::atomic<int> gFailSwapchains{0};
std::atomic<int> gFailPresent{0};  ///< The error to answer the next presentation with, once.
std::atomic<int> gPresented{0};
PFN_vkQueueSubmit gRealSubmit;
PFN_vkQueuePresentKHR gRealPresent;
PFN_vkAcquireNextImageKHR gRealAcquire;
PFN_vkCreateSwapchainKHR gRealCreateSwapchain;

VKAPI_ATTR VkResult VKAPI_CALL submitOrLose(VkQueue queue, uint32_t count, const VkSubmitInfo* info, VkFence fence) {
    if (gLoseDeviceIn >= 0 && gLoseDeviceIn-- == 0) return VK_ERROR_DEVICE_LOST;
    return gRealSubmit(queue, count, info, fence);
}
VKAPI_ATTR VkResult VKAPI_CALL acquireOrRefuse(VkDevice d, VkSwapchainKHR s, uint64_t t, VkSemaphore sem, VkFence f, uint32_t* i) {
    if (gOutOfDate > 0) {
        --gOutOfDate;
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
    return gRealAcquire(d, s, t, sem, f, i);
}
VKAPI_ATTR VkResult VKAPI_CALL createOrFail(VkDevice d, const VkSwapchainCreateInfoKHR* c, const VkAllocationCallbacks* a, VkSwapchainKHR* s) {
    if (gFailSwapchains > 0) {
        --gFailSwapchains;
        *s = VK_NULL_HANDLE;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    return gRealCreateSwapchain(d, c, a, s);
}
VKAPI_ATTR VkResult VKAPI_CALL presentOrFail(VkQueue queue, const VkPresentInfoKHR* info) {
    if (const int error = gFailPresent.exchange(0)) return static_cast<VkResult>(error);
    ++gPresented;
    return gRealPresent(queue, info);
}
void tamper(Gpu& gpu) {
    gRealSubmit = std::exchange(gpu.vk.QueueSubmit, submitOrLose);
    gRealPresent = std::exchange(gpu.vk.QueuePresentKHR, presentOrFail);
    gRealAcquire = std::exchange(gpu.vk.AcquireNextImageKHR, acquireOrRefuse);
    gRealCreateSwapchain = std::exchange(gpu.vk.CreateSwapchainKHR, createOrFail);
}

std::atomic<std::size_t> gCacheSize{0};
std::atomic<int> gCacheReads{0};
VKAPI_ATTR VkResult VKAPI_CALL readCache(VkDevice, VkPipelineCache, std::size_t* size, void* data) {
    if (!data) {
        *size = gCacheSize + 100;  // Drivers are free to promise too much.
        return VK_SUCCESS;
    }
    *size = gCacheSize;
    std::memset(data, 7, *size);
    ++gCacheReads;
    return VK_SUCCESS;
}
}  // namespace

TEST(loop_keeps_what_it_has_compiled_even_if_it_is_killed) {
    std::string directory = (std::filesystem::temp_directory_path() / "lumaport-XXXXXX").string();
    REQUIRE(mkdtemp(directory.data()) != nullptr);
    const std::string path = directory + "/pipelines.bin";
    const auto kept = [&] { return loadChecked(path).size(); };
    gCacheReads = 0;
    gCacheSize = 1000;
    {
        Fixture f([](Gpu& gpu) { gpu.vk.GetPipelineCacheData = readCache; }, devices(path));
        f.loop->setWindow(std::make_shared<FakeWindow>());
        f.loop->submit(f.frame());
        CHECK(eventually([&] { return kept() == 1000; }));  // While everything is still running.
        // Another kind of picture needs other shaders, but this device has known them all along.
        f.loop->submit(f.frame(320, 180, PixelFormat::BGRA));
        REQUIRE(f.waitForShown(2));
        REQUIRE(eventually([&] { return f.framesHeld == 0; }));
        gCacheSize = 2000;
        f.loop->submit(f.frame(320, 90, PixelFormat::UYVY, FieldMode::Field0));
        CHECK(eventually([&] { return kept() == 2000; }));
    }
    CHECK_EQ(gCacheReads.load(), 2);
    {
        // What is there now means nothing to the real driver, which has to do without and then puts it right.
        Fixture f({}, devices(path));
        f.loop->setWindow(std::make_shared<FakeWindow>());
        f.loop->submit(f.frame());
        CHECK(f.waitForShown(1));
        CHECK(eventually([&] { return kept() != 0 && kept() != 2000; }));
    }
    std::filesystem::remove_all(directory);
}

namespace {
// A graphics driver with a memory. Software ones have none.
std::mutex gMemoryMutex;
std::vector<char> gMemory;       // What it would have us save.
std::vector<char> gRemembered;   // What it was given at the start.
std::atomic<bool> gForgetful{false};
PFN_vkCreatePipelineCache gRealCreateCache = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL createCache(VkDevice device, const VkPipelineCacheCreateInfo* info, const VkAllocationCallbacks* allocator, VkPipelineCache* cache) {
    if (info->initialDataSize > 0 && gForgetful) return VK_ERROR_OUT_OF_HOST_MEMORY;
    {
        std::lock_guard lock(gMemoryMutex);
        const char* data = static_cast<const char*>(info->pInitialData);
        gRemembered.assign(data, data + info->initialDataSize);
    }
    const VkPipelineCacheCreateInfo empty{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    return gRealCreateCache(device, &empty, allocator, cache);
}
VKAPI_ATTR VkResult VKAPI_CALL readMemory(VkDevice, VkPipelineCache, std::size_t* size, void* data) {
    std::lock_guard lock(gMemoryMutex);
    if (data) std::memcpy(data, gMemory.data(), std::min(*size, gMemory.size()));
    *size = gMemory.size();
    return VK_SUCCESS;
}
void giveMemory(Gpu& gpu) {
    gRealCreateCache = std::exchange(gpu.vk.CreatePipelineCache, createCache);
    gpu.vk.GetPipelineCacheData = readMemory;
    VkPipelineCacheHeaderVersionOne header{sizeof header, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, gpu.properties.vendorID, gpu.properties.deviceID, {}};
    std::memcpy(header.pipelineCacheUUID, gpu.properties.pipelineCacheUUID, VK_UUID_SIZE);
    std::lock_guard lock(gMemoryMutex);
    gMemory.assign(5000, 'x');
    std::memcpy(gMemory.data(), &header, sizeof header);
}
}  // namespace

TEST(loop_starts_with_what_was_compiled_before) {
    std::string directory = (std::filesystem::temp_directory_path() / "lumaport-XXXXXX").string();
    REQUIRE(mkdtemp(directory.data()) != nullptr);
    const std::string path = directory + "/pipelines.bin";
    gForgetful = false;
    const auto rememberedAtStart = [&] {
        Fixture f({}, std::make_shared<GpuPool>(Gpu::Options{path, /*validation=*/true, /*presentation=*/true, giveMemory}));
        f.loop->setWindow(std::make_shared<FakeWindow>());
        f.loop->submit(f.frame());
        CHECK(f.waitForShown(1));
        std::lock_guard lock(gMemoryMutex);
        return gRemembered;
    };
    CHECK(rememberedAtStart().empty());
    const std::vector<char> saved = loadChecked(path);
    CHECK(saved == gMemory);
    CHECK(rememberedAtStart() == saved);

    // The same from another graphics driver, such as the one before a system update; or only the beginning of it.
    std::vector<char> foreign = saved, cut(saved.begin(), saved.begin() + 20);
    foreign[offsetof(VkPipelineCacheHeaderVersionOne, pipelineCacheUUID)] ^= 1;
    for (const std::vector<char>& useless : {foreign, cut}) {
        REQUIRE(saveChecked(path, useless));
        CHECK(rememberedAtStart().empty());
        CHECK(loadChecked(path) == saved);
    }
    gForgetful = true;  // It wants nothing to do with it, although there is nothing wrong.
    CHECK(rememberedAtStart().empty());
    std::filesystem::remove_all(directory);
}

TEST(loop_hands_on_no_device_that_has_failed) {
    const auto gpus = devices();
    Fixture lasting({}, gpus);
    lasting.loop->setWindow(std::make_shared<FakeWindow>());
    lasting.loop->submit(lasting.frame());
    REQUIRE(lasting.waitForShown(1));
    for (int i = 0; i < 2; ++i) {
        Fixture brief({}, gpus);
        brief.loop->setWindow(std::make_shared<FakeWindow>());
        brief.loop->submit(brief.frame());
        CHECK(brief.waitForShown(1));
    }
    CHECK_EQ(gpus->spare(), 1u);

    gLoseDeviceIn = 0;
    Fixture failing(tamper, gpus);
    failing.loop->setWindow(std::make_shared<FakeWindow>());
    failing.loop->submit(failing.frame());
    REQUIRE(failing.waitForShown(1));
    CHECK_EQ(failing.loop->stats().recoveries, 1);
    CHECK_EQ(failing.gpusUsed.load(), 2);
    CHECK_EQ(gpus->spare(), 0u);

    lasting.loop->submit(lasting.frame());
    CHECK(lasting.waitForShown(2));
    CHECK_EQ(lasting.loop->stats().recoveries, 0);
}

TEST(loop_rebuilds_a_lost_device) {
    Fixture f(tamper);
    f.loop->setWindow(std::make_shared<FakeWindow>());
    f.loop->submit(f.frame());
    REQUIRE(f.waitForShown(1));
    for (int round = 0; round < 3; ++round) {
        gLoseDeviceIn = 0;
        const std::size_t before = f.shownCount();
        for (int i = 0; i < 200 && f.shownCount() < before + 3; ++i) {
            f.loop->submit(f.frame());
            std::this_thread::sleep_for(5ms);
        }
        CHECK(f.shownCount() >= before + 3);
    }
    const RenderStats s = f.loop->stats();
    CHECK_EQ(s.recoveries, 3);
    CHECK_EQ(f.gpusUsed.load(), 4);
    CHECK(!s.failed);
    CHECK(s.lastError.find("VK_ERROR_DEVICE_LOST") != std::string::npos);
}

namespace {

/// When this many more things have been made, the next one fails. Never, if it is negative.
std::atomic<int> gMakeBeforeFailing{-1};

/// Stands in for a function that makes something.
template <auto kFunction, class F>
struct Maker;
template <auto kFunction, class... Args>
struct Maker<kFunction, VkResult(VKAPI_PTR*)(Args...)> {
    static inline std::atomic<VkResult(VKAPI_PTR*)(Args...)> genuine{nullptr};
    static VKAPI_ATTR VkResult VKAPI_CALL make(Args... args) {
        if (gMakeBeforeFailing >= 0 && gMakeBeforeFailing-- == 0) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        return genuine.load()(args...);
    }
};
template <auto kFunction>
void maySometimesFail(VkApi& vk) {
    using M = Maker<kFunction, std::remove_reference_t<decltype(vk.*kFunction)>>;
    if (vk.*kFunction != M::make) M::genuine = std::exchange(vk.*kFunction, M::make);
}

}  // namespace

TEST(loop_recovers_whatever_cannot_be_made) {
    NoValidationErrors guard;  // They would also tell if anything were left behind.
    int things = 0;
    for (int shownBefore = 0; shownBefore < 2; ++things) {
        std::atomic<int> shownWhenItFailed{-1};
        Fixture* fixture = nullptr;
        Fixture f([&](Gpu& gpu) {
            if (fixture->gpusUsed == 2) shownWhenItFailed = static_cast<int>(fixture->shownCount());
            maySometimesFail<&VkApi::AllocateMemory>(gpu.vk);
            maySometimesFail<&VkApi::MapMemory>(gpu.vk);
            maySometimesFail<&VkApi::CreateBuffer>(gpu.vk);
            maySometimesFail<&VkApi::BindBufferMemory>(gpu.vk);
            maySometimesFail<&VkApi::CreateImage>(gpu.vk);
            maySometimesFail<&VkApi::BindImageMemory>(gpu.vk);
            maySometimesFail<&VkApi::CreateImageView>(gpu.vk);
            maySometimesFail<&VkApi::CreateShaderModule>(gpu.vk);
            maySometimesFail<&VkApi::CreateGraphicsPipelines>(gpu.vk);
            maySometimesFail<&VkApi::CreatePipelineLayout>(gpu.vk);
            maySometimesFail<&VkApi::CreateDescriptorSetLayout>(gpu.vk);
            maySometimesFail<&VkApi::CreateDescriptorPool>(gpu.vk);
            maySometimesFail<&VkApi::AllocateDescriptorSets>(gpu.vk);
            maySometimesFail<&VkApi::CreateRenderPass>(gpu.vk);
            maySometimesFail<&VkApi::CreateFramebuffer>(gpu.vk);
            maySometimesFail<&VkApi::CreateCommandPool>(gpu.vk);
            maySometimesFail<&VkApi::AllocateCommandBuffers>(gpu.vk);
            maySometimesFail<&VkApi::CreateFence>(gpu.vk);
            maySometimesFail<&VkApi::CreateSemaphore>(gpu.vk);
            maySometimesFail<&VkApi::CreateQueryPool>(gpu.vk);
            maySometimesFail<&VkApi::CreateSwapchainKHR>(gpu.vk);
        });
        fixture = &f;
        gMakeBeforeFailing = things;
        f.loop->setWindow(std::make_shared<FakeWindow>());
        f.loop->setViewSize({200, 100});
        CHECK(eventually([&] {
            f.loop->submit(f.frame());
            shownBefore = shownWhenItFailed;
            return shownBefore >= 0 && f.shownCount() >= static_cast<std::size_t>(shownBefore) + 2;
        }, 30s));
        CHECK_EQ(f.loop->stats().recoveries, 1);
        f.loop.reset();
        CHECK_EQ(f.framesHeld.load(), 0);
    }
    gMakeBeforeFailing = -1;
    CHECK(things > 40);
}

TEST(loop_replaces_an_outdated_swapchain_without_losing_the_frame) {
    NoValidationErrors guard;
    Fixture f(tamper);
    f.loop->setWindow(std::make_shared<FakeWindow>());
    f.loop->submit(f.frame());
    REQUIRE(f.waitForShown(1));
    gOutOfDate = 2;
    f.loop->submit(f.frame());
    REQUIRE(f.waitForShown(2));
    CHECK_EQ(f.last().sequence, 2u);
    CHECK_EQ(f.loop->stats().recoveries, 0);
    gOutOfDate = 5;  // More than one frame's worth of attempts: it must come back to it by itself.
    f.loop->submit(f.frame());
    REQUIRE(f.waitForShown(3));
    CHECK_EQ(f.last().sequence, 3u);
}

TEST(loop_presents_a_frame_again_if_that_failed) {
    NoValidationErrors guard;
    for (const VkResult error : {VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_SURFACE_LOST_KHR}) {
        Fixture f(tamper);
        f.loop->setWindow(std::make_shared<FakeWindow>());
        f.loop->submit(f.frame());
        REQUIRE(f.waitForShown(1));
        const int before = gPresented;
        gFailPresent = error;
        f.loop->submit(f.frame());  // The only one: a sender of still pictures may never send another.
        REQUIRE(f.waitForShown(2));
        CHECK_EQ(f.last().sequence, 2u);
        CHECK_EQ(gFailPresent.load(), 0);
        CHECK(gPresented > before);
        // From here on everything is as it was.
        for (std::size_t i = 3; i < 10; ++i) {
            f.loop->submit(f.frame());
            REQUIRE(f.waitForShown(i));
        }
        CHECK_EQ(f.gpusUsed.load(), 1);
        CHECK_EQ(f.loop->stats().recoveries, error == VK_ERROR_SURFACE_LOST_KHR ? 1 : 0);
    }
}

TEST(loop_retries_a_window_that_is_not_ready) {
    Fixture f;
    auto window = std::make_shared<FakeWindow>();
    window->failures = 3;
    f.loop->submit(f.frame());  // The only one: a sender of still pictures may never send another.
    f.loop->setWindow(window);
    CHECK(f.waitForShown(1));
    CHECK_EQ(window->creations.load(), 4);
    CHECK(!f.loop->stats().failed);
}

TEST(loop_gives_up_on_a_dead_window_and_accepts_a_new_one) {
    Fixture f;
    auto dead = std::make_shared<FakeWindow>();
    dead->failures = 1000;
    f.loop->setWindow(dead);
    f.loop->submit(f.frame());
    CHECK(eventually([&] { return f.loop->stats().failed; }, 10s));
    const int attempts = dead->creations;
    std::this_thread::sleep_for(200ms);
    CHECK_EQ(dead->creations.load(), attempts);  // It really has stopped trying.
    f.loop->setWindow(std::make_shared<FakeWindow>());
    f.loop->submit(f.frame());
    CHECK(f.waitForShown(1));
    CHECK(!f.loop->stats().failed);
}

TEST(loop_asks_for_less_when_a_swapchain_cannot_be_made) {
    Fixture f(tamper);
    f.loop->setWindow(std::make_shared<FakeWindow>());
    std::this_thread::sleep_for(50ms);
    gFailSwapchains = 1;
    for (int i = 0; i < 100 && f.shownCount() < 1; ++i) {
        VideoFrame frame = f.frame();
        frame.color = {Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020};
        f.loop->submit(std::move(frame));
        std::this_thread::sleep_for(10ms);
    }
    CHECK(f.shownCount() >= 1);
    CHECK(f.loop->stats().encoding == SurfaceEncoding::Srgb);
}

TEST(loop_ignores_absurd_frames) {
    Fixture f;
    f.loop->setWindow(std::make_shared<FakeWindow>());
    VideoFrame huge;
    huge.format = {PixelFormat::UYVY, 16000, 16000, 32000, FieldMode::Progressive};
    huge.planes = *describePlanes(huge.format);
    huge.data = nullptr;  // Touching it would crash.
    f.loop->submit(std::move(huge));
    std::this_thread::sleep_for(50ms);
    f.loop->submit(f.frame());
    CHECK(f.waitForShown(1));
    CHECK_EQ(f.loop->stats().recoveries, 0);
}

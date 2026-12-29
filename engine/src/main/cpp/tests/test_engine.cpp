// The whole engine, from the NDI runtime to the surface: with the fake runtime, and with a genuine one if
// LP_NDI_RUNTIME says where it is.

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "core/base/clock.h"
#include "core/engine/engine.h"
#include "core/video/test_pattern.h"
#include "tests/fake_ndi/fake_ndi_harness.h"
#include "tests/gpu_harness.h"
#include "tests/headless_window.h"
#include "tests/ndi_sender.h"

using namespace lp;
using lptest::eventually;
using lptest::HeadlessWindow;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

/// Does what the app does: one thread that keeps asking for the latest state.
class Pump {
public:
    explicit Pump(std::shared_ptr<Engine> engine) : engine_(std::move(engine)), thread_([this] { run(); }) {}
    ~Pump() {
        stop_ = true;
        thread_.join();
    }
    std::string latest() {
        std::lock_guard lock(mutex_);
        return latest_;
    }
    bool sees(const std::string& text, int timeoutMs = 5000) {
        const bool ok = eventually([&] { return contains(latest(), text); }, timeoutMs);
        if (!ok) std::printf("    waited for %s in\n    %s\n", text.c_str(), latest().c_str());
        return ok;
    }
    std::atomic<int> updates{0};

private:
    void run() {
        uint64_t version = 0;
        while (!stop_) {
            const std::string state = engine_->waitForChange(version, 50);
            if (state.empty()) continue;
            const std::string prefix = "{\"version\":";
            REQUIRE(state.rfind(prefix, 0) == 0);
            const uint64_t next = std::stoull(state.substr(prefix.size()));
            CHECK(next > version);
            CHECK(!contains(state, "null"));  // This is what becomes of a number that is none, and Kotlin does not take it.
            version = next;
            ++updates;
            std::lock_guard lock(mutex_);
            latest_ = state;
        }
    }
    std::shared_ptr<Engine> engine_;
    std::mutex mutex_;
    std::string latest_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

Engine::Config testConfig() {
    Engine::Config config;
    config.receiverName = "Engine test";
    return config;
}

/// Sends frames in the background, 60 per second.
class Feeder {
public:
    explicit Feeder(FakeNdi* fake, FakeVideoFrame frame = {}) : thread_([this, fake, frame]() mutable {
        while (!stop_) {
            frame.timestamp = nowNs() / 100;
            fake->pushVideo(frame);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }) {}
    ~Feeder() {
        stop_ = true;
        thread_.join();
    }

private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace

TEST(engine_explains_a_missing_runtime) {
    auto engine = Engine::create(testConfig());
    Pump pump(engine);
    CHECK(pump.sees("\"status\":\"starting\""));
    CHECK(engine->start({"/nowhere/libndi.so"}, {}) != NdiRuntime::LoadStatus::Ok);
    CHECK(pump.sees("\"status\":\"notFound\""));
    // The built-in patterns still work without it, and a source fails with a reason.
    auto viewer = engine->createViewer();
    viewer->player().open({"Pattern", testPatternUrl(TestPattern::Motion)});
    CHECK(pump.sees("\"state\":\"live\""));
    viewer->player().open({"CAM", "10.0.0.1:5961"});
    CHECK(pump.sees("\"state\":\"failed\",\"error\":\"runtime\""));
}

TEST(engine_plays_a_source_from_discovery_to_surface) {
    lptest::GpuHarness::get();
    lptest::FakeNdiHarness ndi;
    ndi.runtime.reset();
    ndi.fake->setSources({{"STUDIO (Camera 1)", "10.0.0.5:5961"}, {"OB (Graphics)", "10.0.0.6:5961"}});
    ndi.fake->setConnected(true);
    auto engine = Engine::create(testConfig());
    {
        Pump pump(engine);
        CHECK(engine->start({"/nowhere/libndi.so", LP_FAKE_NDI_PATH}, {}) == NdiRuntime::LoadStatus::Ok);
        CHECK(pump.sees("{\"name\":\"OB (Graphics)\",\"url\":\"10.0.0.6:5961\"},{\"name\":\"STUDIO (Camera 1)\",\"url\":\"10.0.0.5:5961\"}"));

        auto viewer = engine->createViewer();
        viewer->renderer().setWindow(std::make_shared<HeadlessWindow>());
        viewer->player().open({"STUDIO (Camera 1)", ""});
        FakeVideoFrame frame;
        frame.width = 640;
        frame.height = 360;
        {
            Feeder feeder(ndi.fake, frame);
            CHECK(pump.sees("\"shown\":true"));
            CHECK(pump.sees("\"width\":640,\"height\":360"));
            CHECK_EQ(ndi.fake->lastReceiver().sourceUrl, "10.0.0.5:5961");  // Filled in from discovery.
            CHECK_EQ(ndi.fake->lastReceiver().receiverName, "Engine test");
            CHECK(eventually([&] { return viewer->renderer().stats().shown > 10; }));
            const std::string stats = viewer->statsJson();
            CHECK(contains(stats, "\"width\":640,\"height\":360"));
            CHECK(contains(stats, "\"receivedFps\":"));
        }
        viewer->player().open({"OB (Graphics)", ""});
        CHECK(pump.sees("\"shown\":false"));  // The old picture does not pass for the new one.
        {
            Feeder feeder(ndi.fake, frame);
            CHECK(pump.sees("\"shown\":true"));
        }
        viewer->player().close();
        CHECK(pump.sees("\"state\":\"idle\""));
        viewer->renderer().setWindow(nullptr);
        viewer.reset();
        CHECK(pump.sees("\"viewers\":[]"));
        engine->setDiscovering(false);
        CHECK_EQ(ndi.fake->liveFinders(), 0);
        engine->setDiscovering(true);
        CHECK(eventually([&] { return ndi.fake->liveFinders() == 1; }));
    }
    engine.reset();
}

TEST(engine_lets_a_new_listener_hear_what_is_going_on_now) {
    lptest::FakeNdiHarness ndi;
    ndi.runtime.reset();
    ndi.fake->setConnected(true);
    auto engine = Engine::create(testConfig());
    REQUIRE(engine->start({LP_FAKE_NDI_PATH}, {}) == NdiRuntime::LoadStatus::Ok);
    auto viewer = engine->createViewer();
    viewer->player().open({"CAM", "10.0.0.5:5961"});
    REQUIRE(eventually([&] { return ndi.fake->liveReceivers() == 1; }));

    std::vector<float> out(480 * 2);
    for (int round = 0; round < 2; ++round) {
        // Another screen is being listened to, and this one goes on receiving.
        for (int i = 0; i < 400; ++i) ndi.fake->pushAudio(48000, 2, 480, -0.5f);
        REQUIRE(eventually([&] { return ndi.fake->pendingAudio() == 0; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        float lowest = 0, highest = 0;
        for (int i = 0; i < 60; ++i) {
            ndi.fake->pushAudio(48000, 2, 480, 0.5f);
            viewer->renderAudio(out.data(), 480);
            const auto [low, high] = std::minmax_element(out.begin(), out.end());
            lowest = std::min(lowest, *low);
            highest = std::max(highest, *high);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(lowest > -0.01f);
        CHECK(highest > 0.45f);
    }
}

/// Everything in a frame except its memory is up to whoever sends it.
TEST(engine_survives_whatever_a_sender_sends) {
    lptest::GpuHarness::get();
    lptest::FakeNdiHarness ndi;
    ndi.runtime.reset();
    ndi.fake->setConnected(true);
    auto engine = Engine::create(testConfig());
    REQUIRE(engine->start({LP_FAKE_NDI_PATH}, {}) == NdiRuntime::LoadStatus::Ok);
    {
        Pump pump(engine);
        auto viewer = engine->createViewer();
        viewer->renderer().setWindow(std::make_shared<HeadlessWindow>());
        viewer->player().open({"CAM", "10.0.0.5:5961"});
        REQUIRE(eventually([&] { return ndi.fake->liveReceivers() == 1; }));

        std::mt19937 random(1);
        const auto one = [&](const auto& list) { return list[random() % std::size(list)]; };
        constexpr int sizes[] = {INT_MIN, -1, 0, 1, 2, 3, 64, 101, 720, 16384, 16385, INT_MAX};
        constexpr int strides[] = {-1, 0, 0, 0, 1, 3, 1 << 15, 1 << 17, INT_MAX};
        constexpr int rates[] = {INT_MIN, -1, 0, 1, 60, 1001, 60000, INT_MAX};
        constexpr int64_t times[] = {INT64_MIN, -1, 0, 1, INT64_MAX / 100, INT64_MAX / 100 + 1, INT64_MAX - 1, INT64_MAX};
        constexpr float numbers[] = {NAN, INFINITY, -INFINITY, -1, 0, 1e-30f, 0.5f, 1.5f, 1e30f};
        constexpr uint32_t formats[] = {'U' | 'Y' << 8 | 'V' << 16 | 'Y' << 24, 'U' | 'Y' << 8 | 'V' << 16 | 'A' << 24, 'P' | '2' << 8 | '1' << 16 | '6' << 24,
                                        'P' | 'A' << 8 | '1' << 16 | '6' << 24, 'N' | 'V' << 8 | '1' << 16 | '2' << 24, 'I' | '4' << 8 | '2' << 16 | '0' << 24,
                                        'B' | 'G' << 8 | 'R' << 16 | 'A' << 24, 'N' | 'B' << 8 | '4' << 16 | '8' << 24, 'N' | 'A' << 8 | '4' << 16 | 'G' << 24, INT_MAX};
        constexpr const char* words[] = {"<ndi_color_info ", "<ndi_tally_echo ", "transfer=\"", "bt_2100_pq\" ", "bt_2100_hlg\" ", "matrix='", "bt_2020' ",
                                         "on_program=\"true\" ", "/>", "<", ">", "&#0;", "&#xD800;", "\xFF\xC0", "\"", "=", "<!--", "]]>", " "};
        constexpr int audioRates[] = {INT_MIN, 0, 7999, 8000, 44100, 48000, 384000, 384001, INT_MAX};
        constexpr int channels[] = {INT_MIN, 0, 1, 2, 6, 256, 257, INT_MAX};
        constexpr int samples[] = {INT_MIN, 0, 1, 2, 800, 4800, INT_MAX};
        const auto nonsense = [&] {
            std::string text;
            for (std::size_t n = random() % 12; n > 0; --n) text += one(words);
            return text;
        };
        std::vector<float> out(480 * 2);
        for (int i = 0; i < 400; ++i) {
            FakeVideoFrame frame;
            frame.width = one(sizes);
            frame.height = std::abs(static_cast<int64_t>(frame.width)) > 1000 ? 1 + static_cast<int>(random() % 3) : one(sizes);
            frame.stride = frame.height > 1000 ? 0 : one(strides);  // Or the stand-in would need gigabytes.
            frame.fourCC = one(formats);
            frame.frameFormatType = static_cast<int>(random() % 5);
            frame.rateN = one(rates);
            frame.rateD = one(rates);
            frame.timestamp = one(times);
            frame.metadata = nonsense();
            frame.aspect = one(numbers);
            frame.nullData = random() % 50 == 0;
            ndi.fake->pushVideo(frame);
            const int count = one(samples);
            ndi.fake->pushAudio(one(audioRates), count > 4800 ? 0 : one(channels), count, one(numbers));
            ndi.fake->pushMetadata(nonsense(), random() % 4 ? -1 : one(sizes));
            REQUIRE(eventually([&] { return ndi.fake->pendingVideo() == 0 && ndi.fake->pendingAudio() == 0; }));
            viewer->renderAudio(out.data(), 480);
            for (const float sample : out) REQUIRE(std::fabs(sample) <= 1);
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        // It still works, and shows what comes next.
        const int64_t before = viewer->renderer().stats().shown;
        CHECK(before > 10);
        FakeVideoFrame good;
        good.width = 640;
        good.height = 360;
        Feeder feeder(ndi.fake, good);
        CHECK(pump.sees("\"width\":640,\"height\":360"));
        CHECK(eventually([&] { return viewer->renderer().stats().shown > before + 10; }));
        CHECK(!contains(viewer->statsJson(), "null"));
        viewer->player().close();
    }
    engine.reset();
    CHECK_EQ(ndi.fake->outstandingFrames(), 0);
    for (const std::string& problem : ndi.fake->misuse()) CHECK_EQ(problem, std::string());
}

TEST(engine_restarts_the_runtime_while_playing) {
    lptest::GpuHarness::get();
    lptest::FakeNdiHarness ndi;
    ndi.runtime.reset();
    ndi.fake->setSources({{"CAM", "10.0.0.5:5961"}});
    ndi.fake->setConnected(true);
    auto engine = Engine::create(testConfig());
    REQUIRE(engine->start({LP_FAKE_NDI_PATH}, {}) == NdiRuntime::LoadStatus::Ok);
    {
        Pump pump(engine);
        Feeder feeder(ndi.fake);
        auto shown = engine->createViewer();
        shown->renderer().setWindow(std::make_shared<HeadlessWindow>());
        shown->player().open({"CAM", ""});
        auto hidden = engine->createViewer();  // Has no window, so its frames are never drawn.
        hidden->player().open({"CAM", ""});
        const auto bothLive = [&] { return shown->player().info().state == PlayerState::Live && hidden->player().info().state == PlayerState::Live; };
        for (int round = 0; round < 3; ++round) {
            CHECK(eventually(bothLive));
            Engine::Network network;
            network.showLocalSources = round % 2 == 0;
            network.ndi.groups = round % 2 ? "Public,Studio" : "";
            CHECK(engine->start({LP_FAKE_NDI_PATH}, network) == NdiRuntime::LoadStatus::Ok);
        }
        CHECK(eventually(bothLive));
        CHECK_EQ(ndi.fake->liveReceivers(), 2);
        // Losing the library altogether is not the end either.
        CHECK(engine->start({"/nowhere"}, {}) == NdiRuntime::LoadStatus::NotFound);
        CHECK(eventually([&] { return shown->player().info().state == PlayerState::Failed; }));
        CHECK_EQ(ndi.fake->liveReceivers(), 0);
        CHECK(engine->start({LP_FAKE_NDI_PATH}, {}) == NdiRuntime::LoadStatus::Ok);
        CHECK(eventually([&] { return shown->player().info().state == PlayerState::Live; }));
    }
    engine.reset();
}

TEST(engine_viewers_wait_for_the_runtime) {
    lptest::FakeNdiHarness ndi;
    ndi.runtime.reset();
    const NdiSource camera = {"STUDIO (Camera 1)", "10.0.0.5:5961"};
    auto engine = Engine::create(testConfig());

    // At the start of the app, with the screens of the last time: nobody can say yet that there is no runtime.
    const auto saved = engine->createViewer(), pattern = engine->createViewer();
    saved->player().open(camera);
    pattern->player().open({"Pattern", testPatternUrl(TestPattern::Motion)});
    CHECK(eventually([&] { return pattern->player().info().state == PlayerState::Live; }));
    CHECK(eventually([&] { return saved->player().info().state == PlayerState::Connecting; }));
    CHECK_EQ(ndi.fake->receiversCreated(), 0);
    const double uptime = pattern->player().stats().uptimeSeconds;
    CHECK(engine->start({LP_FAKE_NDI_PATH}, {}) == NdiRuntime::LoadStatus::Ok);
    CHECK(eventually([&] { return ndi.fake->receiversCreated() == 1; }));
    CHECK(pattern->player().info().state == PlayerState::Live);  // It has not been interrupted.
    CHECK(pattern->player().stats().uptimeSeconds >= uptime);

    // Viewers that come and go while the runtime is being replaced again and again.
    std::atomic<bool> done{false};
    std::thread admin([&] {
        for (int i = 0; i < 25; ++i) {
            Engine::Network network;
            network.ndi.extraIps = i % 2 ? "10.0.0.5" : "10.0.0.6";
            CHECK(engine->start({LP_FAKE_NDI_PATH}, network) == NdiRuntime::LoadStatus::Ok);
        }
        done = true;
    });
    std::vector<std::shared_ptr<Viewer>> viewers;
    while (!done) {
        viewers.push_back(engine->createViewer());
        viewers.back()->player().open(camera);
        if (viewers.size() > 6) viewers.erase(viewers.begin());
        std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
    admin.join();
    // Every one of them has got its receiver, and none has given up.
    for (const auto& viewer : viewers) {
        viewer->player().settle();
        CHECK(viewer->player().info().state == PlayerState::Connecting);
    }
    CHECK_EQ(ndi.fake->liveReceivers(), static_cast<int>(viewers.size()) + 1);
}

TEST(engine_can_be_taken_apart_in_any_order) {
    lptest::FakeNdiHarness ndi;
    ndi.runtime.reset();
    ndi.fake->setSources({{"CAM", "10.0.0.5:5961"}});
    ndi.fake->setConnected(true);
    for (int order = 0; order < 6; ++order) {
        auto engine = Engine::create(testConfig());
        engine->start({LP_FAKE_NDI_PATH}, {});
        auto viewer = engine->createViewer();
        viewer->player().open({"CAM", ""});
        Feeder feeder(ndi.fake);
        std::this_thread::sleep_for(std::chrono::milliseconds(order * 7));
        std::thread waiting([&, held = engine] { while (!held->waitForChange(~0ull, 10'000).empty()) {} });
        if (order % 3 == 0) {
            engine->shutDown();
            engine.reset();
            waiting.join();
            viewer.reset();
        } else if (order % 3 == 1) {
            viewer.reset();
            engine->shutDown();
            waiting.join();
            engine.reset();
        } else {
            engine->shutDown();
            std::thread other([v = std::move(viewer)]() mutable { v.reset(); });
            engine.reset();
            other.join();
            waiting.join();
        }
    }
}

TEST(engine_real_runtime_end_to_end) {
    const std::string path = lptest::realRuntimePath();
    lptest::GpuHarness::get();
    Engine::Config config = testConfig();
    auto engine = Engine::create(config);
    Engine::Network network;
    network.showLocalSources = true;
    REQUIRE(engine->start({path}, network) == NdiRuntime::LoadStatus::Ok);

    lptest::NdiSender sender("engine");
    std::vector<uint8_t> pixels(static_cast<std::size_t>(1280 * 720 * 2), 128);
    NDIlib_video_frame_v2_t frame;
    frame.xres = 1280;
    frame.yres = 720;
    frame.FourCC = NDIlib_FourCC_type_UYVY;
    frame.frame_rate_N = 20;
    frame.frame_rate_D = 1;
    frame.p_data = pixels.data();
    frame.line_stride_in_bytes = 1280 * 2;
    std::vector<float> tone(2 * 2400, 0.1f);
    NDIlib_audio_frame_v3_t sound;
    sound.sample_rate = 48000;
    sound.no_channels = 2;
    sound.no_samples = 2400;
    sound.FourCC = NDIlib_FourCC_audio_type_FLTP;
    sound.p_data = reinterpret_cast<uint8_t*>(tone.data());
    sound.channel_stride_in_bytes = 2400 * 4;

    Pump pump(engine);
    auto viewer = engine->createViewer();
    viewer->renderer().setWindow(std::make_shared<HeadlessWindow>());
    viewer->player().open({sender.name, ""});  // Only the name: the address has to come from discovery.
    std::vector<double> delays;
    int64_t shown = 0;
    const int64_t end = nowNs() + 15 * kNsPerSec;
    while (nowNs() < end && delays.size() < 60) {
        const int64_t sent = nowNs();
        sender.video(frame);
        sender.audio(sound);
        // Slow enough that whatever shows up next must be this frame.
        while (nowNs() - sent < 50 * kNsPerMs) {
            const int64_t now = viewer->renderer().stats().shown;
            if (now > shown) {
                delays.push_back(nsToMs(nowNs() - sent));
                shown = now;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
    }
    REQUIRE(delays.size() >= 60);
    std::sort(delays.begin(), delays.end());
    std::printf("    sent to shown at 1280x720, software GPU: median %.1f ms, 95%% %.1f ms\n", delays[delays.size() / 2], delays[delays.size() * 95 / 100]);
    std::printf("    %s\n", viewer->statsJson().c_str());
    CHECK(pump.sees("\"state\":\"live\""));
    CHECK(pump.sees("\"channels\":2"));
    // The runtime can be restarted underneath it with other settings, and playback picks up again.
    network.ndi.groups = "Public";
    REQUIRE(engine->start({path}, network) == NdiRuntime::LoadStatus::Ok);
    const int64_t before = viewer->renderer().stats().shown;
    CHECK(eventually([&] {
        sender.video(frame);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return viewer->renderer().stats().shown > before + 5;
    }, 15'000));
}

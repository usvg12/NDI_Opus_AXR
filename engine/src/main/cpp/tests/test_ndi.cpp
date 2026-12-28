#include <dlfcn.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>

#include "core/base/clock.h"
#include "core/ndi/finder.h"
#include "core/ndi/ndi_receiver.h"
#include "core/ndi/ndi_runtime.h"
#include "tests/fake_ndi/fake_ndi.h"
#include "tests/testing.h"

#ifndef LP_FAKE_NDI_PATH
#error "The build defines where the fake runtime is"
#endif

using namespace lp;

namespace {

struct Harness {
    Harness() {
        auto loaded = NdiRuntime::load({LP_FAKE_NDI_PATH});
        REQUIRE(loaded.status == NdiRuntime::LoadStatus::Ok);
        runtime = loaded.runtime;
        void* library = dlopen(LP_FAKE_NDI_PATH, RTLD_NOW | RTLD_NOLOAD);
        REQUIRE(library != nullptr);
        fake = reinterpret_cast<FakeNdiControl>(dlsym(library, "fake_ndi_control"))();
        fake->reset();
    }
    ~Harness() {
        CHECK_EQ(fake->outstandingFrames(), 0);
        CHECK_EQ(fake->liveReceivers(), 0);
        CHECK_EQ(fake->liveFinders(), 0);
        for (const std::string& problem : fake->misuse()) lptest::fail(__FILE__, __LINE__, "misuse of NDI: " + problem);
    }
    std::shared_ptr<NdiRuntime> runtime;
    FakeNdi* fake = nullptr;
};

bool eventually(const std::function<bool()>& condition, int timeoutMs = 3000) {
    const int64_t deadline = nowNs() + timeoutMs * kNsPerMs;
    while (nowNs() < deadline) {
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return condition();
}

/// Keeps everything it is given.
struct Recorder : StreamListener {
    void onVideoFrame(VideoFrame f) override {
        std::lock_guard lock(mutex);
        frames.push_back(std::move(f));
    }
    void onAudioBlock(const AudioBlock& b) override {
        std::lock_guard lock(mutex);
        ++audioBlocks;
        lastSample = b.channel(b.channels - 1)[b.samples - 1];
    }
    void onMetadata(std::string_view xml) override {
        std::lock_guard lock(mutex);
        metadata.emplace_back(xml);
    }
    std::size_t frameCount() {
        std::lock_guard lock(mutex);
        return frames.size();
    }
    std::mutex mutex;
    std::vector<VideoFrame> frames;
    int audioBlocks = 0;
    float lastSample = 0;
    std::vector<std::string> metadata;
};

NdiReceiver::Options optionsFor(const std::string& name) {
    NdiReceiver::Options o;
    o.source = {name, "127.0.0.1:5961"};
    return o;
}

}  // namespace

TEST(runtime_load_failures_are_told_apart) {
    CHECK_EQ(NdiRuntime::load({"/nonexistent/libndi.so", "libsurely_not_here.so"}).status, NdiRuntime::LoadStatus::NotFound);

    const std::string junk = std::string(LP_FAKE_NDI_PATH) + ".junk";
    std::FILE* f = std::fopen(junk.c_str(), "w");
    std::fputs("not a library", f);
    std::fclose(f);
    const auto bad = NdiRuntime::load({"/nonexistent/libndi.so", junk});
    std::remove(junk.c_str());
    CHECK_EQ(bad.status, NdiRuntime::LoadStatus::NotLoadable);
    CHECK_EQ(bad.path, junk);
    CHECK(!bad.detail.empty());

    const auto wrong = NdiRuntime::load({"libm.so.6"});
    CHECK_EQ(wrong.status, NdiRuntime::LoadStatus::NotNdi);
    CHECK(wrong.detail.find("NDIlib_recv_create_v3") != std::string::npos);
}

TEST(runtime_that_refuses_to_start_is_reported) {
    Harness h;
    h.fake->failInitialize(true);
    CHECK_EQ(NdiRuntime::load({LP_FAKE_NDI_PATH}).status, NdiRuntime::LoadStatus::InitializeFailed);
    h.fake->failInitialize(false);
}

TEST(finder_reports_changes_sorted_and_unique) {
    Harness h;
    std::mutex m;
    std::vector<std::vector<NdiSource>> seen;
    h.fake->setSources({{"B (2)", "10.0.0.2:5961"}, {"A (1)", ""}, {"B (2)", "10.0.0.3:5961"}, {"", "x"}});
    Finder finder(h.runtime, {}, [&](const std::vector<NdiSource>& s) {
        std::lock_guard lock(m);
        seen.push_back(s);
    });
    REQUIRE(eventually([&] { return finder.current().size() == 2; }));
    CHECK_EQ(finder.current()[0].name, std::string("A (1)"));
    CHECK_EQ(finder.current()[1].name, std::string("B (2)"));
    h.fake->setSources({{"A (1)", "10.0.0.9:5961"}});
    REQUIRE(eventually([&] { return finder.current().size() == 1; }));
    CHECK_EQ(finder.current()[0].url, std::string("10.0.0.9:5961"));
    h.fake->setSources({{"A (1)", "10.0.0.9:5961"}});  // No change, so no report.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard lock(m);
    CHECK_EQ(seen.size(), std::size_t{2});
}

TEST(finder_keeps_trying_when_discovery_cannot_start) {
    Harness h;
    h.fake->failNextFinders(1);
    h.fake->setSources({{"A (1)", ""}});
    Finder finder(h.runtime, {}, [](const auto&) {});
    CHECK(eventually([&] { return finder.current().size() == 1; }));
}

TEST(receiver_asks_for_what_it_needs) {
    Harness h;
    Recorder r;
    auto options = optionsFor("CAM (1)");
    options.receiverName = "Headset <1>";
    {
        auto receiver = NdiReceiver::create(h.runtime, options, r);
        REQUIRE(receiver != nullptr);
        const FakeReceiverSettings s = h.fake->lastReceiver();
        CHECK_EQ(s.sourceName, std::string("CAM (1)"));
        CHECK_EQ(s.sourceUrl, std::string("127.0.0.1:5961"));
        CHECK_EQ(s.colorFormat, static_cast<int>(NDIlib_recv_color_format_best));
        CHECK_EQ(s.bandwidth, static_cast<int>(NDIlib_recv_bandwidth_highest));
        CHECK(s.allowFields);
        REQUIRE(h.fake->connectionMetadata().size() == 1);
        CHECK(h.fake->connectionMetadata()[0].find("Headset &lt;1&gt;") != std::string::npos);
        REQUIRE(!h.fake->sentMetadata().empty());
        CHECK_EQ(h.fake->sentMetadata()[0], std::string("<ndi_video_codec type=\"hardware\"/>"));
    }
    options.precision = NdiReceiver::Precision::Fastest;
    options.bandwidth = NdiReceiver::Bandwidth::Preview;
    auto receiver = NdiReceiver::create(h.runtime, options, r);
    CHECK_EQ(h.fake->lastReceiver().colorFormat, static_cast<int>(NDIlib_recv_color_format_fastest));
    CHECK_EQ(h.fake->lastReceiver().bandwidth, static_cast<int>(NDIlib_recv_bandwidth_lowest));
}

TEST(receiver_creation_failure_is_survivable) {
    Harness h;
    Recorder r;
    h.fake->failNextReceivers(1);
    CHECK(NdiReceiver::create(h.runtime, optionsFor("X"), r) == nullptr);
    CHECK(NdiReceiver::create(h.runtime, optionsFor("X"), r) != nullptr);
}

TEST(frames_arrive_intact_and_may_outlive_the_receiver) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    FakeVideoFrame f;
    f.width = 1366;
    f.height = 768;
    f.stride = 2752;
    f.timestamp = 1234567;
    f.rateN = 60000;
    f.rateD = 1001;
    f.fill = 0x5A;
    h.fake->pushVideo(f);
    f.fill = 0x5B;
    h.fake->pushVideo(f);
    REQUIRE(eventually([&] { return r.frameCount() == 2; }));
    receiver.reset();
    CHECK_EQ(h.fake->liveReceivers(), 1);  // Kept alive by the frames alone.

    const VideoFrame& v = r.frames[0];
    CHECK_EQ(v.format.strideBytes, 2752);
    CHECK_EQ(v.sequence, uint64_t{0});
    CHECK_EQ(r.frames[1].sequence, uint64_t{1});
    CHECK_EQ(v.timestamp100ns, int64_t{1234567});
    CHECK_NEAR(v.rate.hz(), 59.94, 0.001);
    CHECK_EQ(v.intervalNs(), int64_t{16683333});
    const std::size_t last = v.planes.plane[0].offset + v.planes.plane[0].sizeBytes() - 1;
    CHECK_EQ(static_cast<int>(v.data[last]), 0x5A);
    r.frames.clear();
    CHECK_EQ(h.fake->liveReceivers(), 0);
}

TEST(malformed_frames_are_returned_not_shown) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    const auto push = [&](auto change) {
        FakeVideoFrame f;
        change(f);
        h.fake->pushVideo(f);
    };
    push([](auto& f) { f.width = 0; });
    push([](auto& f) { f.height = -5; });
    push([](auto& f) { f.stride = 3; });
    push([](auto& f) { f.width = 1 << 30; });
    push([](auto& f) { f.fourCC = 0x12345678; });
    push([](auto& f) { f.frameFormatType = 77; });
    push([](auto& f) { f.nullData = true; });
    push([](auto&) {});
    REQUIRE(eventually([&] { return r.frameCount() == 1; }));
    CHECK_EQ(receiver->health().rejectedFrames, int64_t{7});
    CHECK_EQ(h.fake->outstandingFrames(), 1);
}

TEST(colour_metadata_carries_over_briefly) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    const auto show = [&](const std::string& xml) {
        const std::size_t before = r.frameCount();
        FakeVideoFrame f;
        f.metadata = xml;
        h.fake->pushVideo(f);
        REQUIRE(eventually([&] { return r.frameCount() == before + 1; }));
        std::lock_guard lock(r.mutex);
        return std::pair{r.frames.back().color, r.frames.back().colorFromMetadata};
    };
    CHECK(show("") == (std::pair{ColorDescription{}, false}));
    const ColorDescription hlg{Matrix::Bt2020, Transfer::Hlg, Primaries::Bt2020};
    CHECK(show("<ndi_color_info transfer='bt_2100_hlg' matrix='bt_2020' primaries='bt_2020'/>") == (std::pair{hlg, true}));
    CHECK(show("") == (std::pair{hlg, true}));                        // An unannotated frame in between.
    CHECK(show("<ndi_other/>") == (std::pair{hlg, true}));
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(show("") == (std::pair{ColorDescription{}, false}));        // The sender really has stopped.
}

TEST(audio_and_metadata_are_delivered_and_checked) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    h.fake->pushAudio(48000, 2, 800, 0.25f);
    h.fake->pushAudio(0, 2, 800, 1.0f);
    h.fake->pushAudio(48000, 1000, 8, 1.0f);
    h.fake->pushMetadata("<a/>");
    h.fake->pushMetadata("<b/>", 0);      // Length left unset.
    h.fake->pushMetadata("<c/>", 3000);   // Length overstated.
    REQUIRE(eventually([&] {
        std::lock_guard lock(r.mutex);
        return r.metadata.size() == 3 && r.audioBlocks == 1;
    }));
    CHECK(eventually([&] { return h.fake->outstandingFrames() == 0; }));
    CHECK_EQ(r.lastSample, 0.25f);
    CHECK_EQ(r.metadata[0], std::string("<a/>"));
    CHECK_EQ(r.metadata[1], std::string("<b/>"));
    CHECK_EQ(r.metadata[2], std::string("<c/>"));
}

TEST(broken_connection_does_not_spin) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    h.fake->setBroken(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const int64_t before = h.fake->captureCalls();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(h.fake->captureCalls() - before < 3 * 20);  // Three threads at up to 50 calls a second each.
    h.fake->setBroken(false);
    h.fake->pushVideo({});
    CHECK(eventually([&] { return r.frameCount() == 1; }));
}

TEST(health_tally_and_ptz) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    CHECK(!receiver->health().connected);
    h.fake->setConnected(true);
    h.fake->setPtzSupported(true);
    h.fake->setDropped(7);
    h.fake->setQueued(3);
    CHECK(eventually([&] { return receiver->health().ptzSupported; }));
    const StreamHealth health = receiver->health();
    CHECK(health.connected);
    CHECK_EQ(health.videoDropped, int64_t{7});
    CHECK_EQ(health.videoQueue, 3);
    CHECK_EQ(health.webControlUrl, std::string("http://camera.example/"));
    CHECK(receiver->setTally(true, false));
    CHECK(h.fake->tally() == std::pair(true, false));
    CHECK(receiver->sendPtz({PtzCommand::Kind::PanTiltSpeed, 5, -0.5f, 0}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::RecallPreset, 1, 0, 500}));
    CHECK(!receiver->sendPtz({PtzCommand::Kind::AutoFocus}));  // This runtime does not have the entry point.
    REQUIRE(h.fake->ptzLog().size() == 2);
    CHECK_EQ(h.fake->ptzLog()[0], std::string("panTilt 1.000000 -0.500000"));
    CHECK_EQ(h.fake->ptzLog()[1], std::string("recall 99 1.000000"));
}

TEST(receivers_can_be_replaced_rapidly_under_load) {
    Harness h;
    Recorder r;
    std::atomic<bool> stop{false};
    std::thread sender([&] {
        while (!stop) {
            if (h.fake->pendingVideo() < 8) h.fake->pushVideo({});
            h.fake->pushAudio(48000, 2, 64, 0.1f);
            h.fake->pushMetadata("<x/>");
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });
    for (int i = 0; i < 40; ++i) {
        auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 7));
        receiver->setTally(i & 1, false);
        receiver.reset();
        std::lock_guard lock(r.mutex);
        if (i % 3 == 0) r.frames.clear();
    }
    stop = true;
    sender.join();
    r.frames.clear();
}

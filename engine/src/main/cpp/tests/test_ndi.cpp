#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>

#include "core/base/clock.h"
#include "core/ndi/finder.h"
#include "core/ndi/ndi_receiver.h"
#include "core/ndi/ndi_runtime.h"
#include "tests/fake_ndi/fake_ndi_harness.h"
#include "tests/testing.h"

using namespace lp;
using lptest::eventually;
using Harness = lptest::FakeNdiHarness;

namespace {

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

TEST(runtime_that_refuses_to_start_gives_way_to_the_next) {
    Harness h;
    const std::string another = std::string(LP_FAKE_NDI_PATH) + ".another";
    std::filesystem::copy_file(LP_FAKE_NDI_PATH, another, std::filesystem::copy_options::overwrite_existing);
    h.fake->failInitialize(true);
    const auto loaded = NdiRuntime::load({LP_FAKE_NDI_PATH, another, "/nonexistent/libndi.so"});
    h.fake->failInitialize(false);
    std::filesystem::remove(another);
    CHECK_EQ(loaded.status, NdiRuntime::LoadStatus::Ok);
    CHECK_EQ(loaded.path, another);
    CHECK(loaded.runtime != nullptr);
    CHECK_EQ(loaded.detail, std::string());
}

TEST(runtime_version_is_understood) {
    CHECK(parseNdiVersion(Harness::kVersion63) == (NdiVersion{6, 3}));
    CHECK(parseNdiVersion(Harness::kVersion64) == (NdiVersion{6, 4}));
    CHECK(parseNdiVersion("NDI SDK ANDROID 01:02:03 Dec  1 2027 10.12.1.0\n") == (NdiVersion{10, 12}));
    CHECK(parseNdiVersion("6.4") == (NdiVersion{6, 4}));
    CHECK(parseNdiVersion("6.5.0-beta") == (NdiVersion{6, 5}));
    for (const char* text : {"", " ", "unknown", "NDI SDK 12:51:52 Apr 13 2026", "6", "6.", ".4", "-6.4", "6.-4", "99999999999.4", "v6.4"}) {
        CHECK(parseNdiVersion(text) == NdiVersion{});
    }
    CHECK((NdiVersion{6, 10} > NdiVersion{6, 4}) && (NdiVersion{7, 0} > NdiVersion{6, 4}) && (NdiVersion{5, 6} < NdiVersion{6, 4}));
    Harness h(Harness::kVersion63);
    CHECK(h.runtime->isAtLeast({6, 3}));
    CHECK(!h.runtime->isAtLeast({6, 4}));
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
        CHECK_EQ(s.colorFormat, Harness::kColorFormatBest444);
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

TEST(older_runtimes_are_only_asked_for_what_they_know) {
    for (const char* version : {Harness::kVersion63, "something else"}) {
        Harness h(version);
        Recorder r;
        auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
        CHECK_EQ(h.fake->lastReceiver().colorFormat, static_cast<int>(NDIlib_recv_color_format_best));
    }
}

TEST(receiver_is_advertised_only_where_that_cannot_crash) {
    for (const bool safe : {false, true}) {
        Harness h(safe ? Harness::kVersion64 : Harness::kVersion63);
        Recorder r;
        auto options = optionsFor("CAM (1)");
        {
            auto receiver = NdiReceiver::create(h.runtime, options, r);
            CHECK_EQ(h.fake->liveAdvertisers(), 0);  // Creating one without a server would block.
        }
        options.discoveryServers = " 10.0.0.5 ; studio:5959";
        auto receiver = NdiReceiver::create(h.runtime, options, r);
        CHECK_EQ(h.fake->advertisedReceivers(), safe ? 1 : 0);
        CHECK_EQ(h.fake->lastDiscoveryServer(), std::string(safe ? "10.0.0.5,studio:5959" : ""));
        h.fake->pushVideo({});
        REQUIRE(eventually([&] { return r.frameCount() == 1; }));
        receiver.reset();
        CHECK_EQ(h.fake->liveAdvertisers(), 0);  // Although a frame still keeps the receiver itself alive.
        CHECK_EQ(h.fake->liveReceivers(), 1);
        r.frames.clear();
    }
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

TEST(full_chroma_formats_are_recognised) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("PC (Screen)"), r);
    const struct { uint32_t fourCC; PixelFormat pixel; int bits; bool alpha; int planes; } cases[] = {
        {942948686, PixelFormat::NA48, 8, false, 3},   // The values that NDI 6.4's own headers have.
        {942948942, PixelFormat::NB48, 8, true, 4},
        {1194606926, PixelFormat::NA4G, 16, false, 3},
        {1194607182, PixelFormat::NB4G, 16, true, 4},
    };
    for (const auto& c : cases) {
        FakeVideoFrame f;
        f.fourCC = c.fourCC;
        f.width = 1366;
        f.height = 768;
        f.stride = 2752;
        h.fake->pushVideo(f);
    }
    REQUIRE(eventually([&] { return r.frameCount() == 4; }));
    for (std::size_t i = 0; i < 4; ++i) {
        const VideoFrame& v = r.frames[i];
        CHECK_EQ(v.format.pixel, cases[i].pixel);
        CHECK_EQ(v.format.bitDepth(), cases[i].bits);
        CHECK_EQ(v.format.hasAlpha(), cases[i].alpha);
        CHECK_EQ(v.planes.count, cases[i].planes);
        CHECK_EQ(std::string(samplingOf(v.format.pixel)), std::string("4:4:4"));
    }
    r.frames.clear();
}

TEST(lines_without_padding_may_have_no_stride) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    FakeVideoFrame f;
    f.stride = -1;
    h.fake->pushVideo(f);
    REQUIRE(eventually([&] { return r.frameCount() == 1; }));
    CHECK_EQ(r.frames[0].format.strideBytes, 128);
    CHECK_EQ(r.frames[0].planes.plane[0].strideBytes, std::size_t{128});
    r.frames.clear();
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
    push([](auto& f) { f.width = 1 << 30; f.stride = -1; });
    push([](auto& f) { f.fourCC = 0x12345678; });
    push([](auto& f) { f.frameFormatType = 77; });
    push([](auto& f) { f.nullData = true; });
    push([](auto&) {});
    REQUIRE(eventually([&] { return r.frameCount() == 1; }));
    CHECK_EQ(receiver->health().rejectedFrames, int64_t{8});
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

TEST(an_aspect_ratio_that_is_not_a_number_is_none) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    for (const auto& [said, kept] : {std::pair{1.5f, 1.5f}, std::pair{std::nanf(""), 0.0f}, std::pair{HUGE_VALF, 0.0f}}) {
        const std::size_t before = r.frameCount();
        FakeVideoFrame f;
        f.aspect = said;
        h.fake->pushVideo(f);
        REQUIRE(eventually([&] { return r.frameCount() == before + 1; }));
        std::lock_guard lock(r.mutex);
        CHECK_EQ(r.frames.back().pictureAspect, kept);
    }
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
    CHECK(receiver->sendPtz({PtzCommand::Kind::ZoomSpeed, 0.25f}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::FocusSpeed, -7}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::AutoFocus}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::StorePreset, 0, 0, -3}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::RecallPreset, 1, 0, 500}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::AutoWhiteBalance}));
    CHECK(receiver->sendPtz({PtzCommand::Kind::AutoExposure}));
    const std::vector<std::string> expected = {"panTilt 1.000000 -0.500000", "zoom 0.250000", "focus -1.000000", "autoFocus", "store 0", "recall 99 1.000000", "autoWhiteBalance", "autoExposure"};
    CHECK(h.fake->ptzLog() == expected);
    // Not every runtime has all of these entry points.
    const_cast<NdiApi&>(h.runtime->api()).recv_ptz_auto_focus = nullptr;
    CHECK(!receiver->sendPtz({PtzCommand::Kind::AutoFocus}));
    CHECK(h.fake->ptzLog() == expected);
}

TEST(every_format_is_recognised_by_its_code) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    h.fake->setConnected(true);
    for (int i = 0; i <= static_cast<int>(PixelFormat::NB4G); ++i) {
        const auto format = static_cast<PixelFormat>(i);
        const std::string code = toString(format);  // The four letters are the code.
        REQUIRE(code.size() == 4);
        FakeVideoFrame frame;
        frame.fourCC = 0;
        for (std::size_t k = 0; k < 4; ++k) frame.fourCC |= static_cast<uint32_t>(static_cast<unsigned char>(code[k])) << (8 * k);
        frame.stride = tightStride(format, frame.width);
        h.fake->pushVideo(frame);
        REQUIRE(eventually([&] { return r.frameCount() == static_cast<std::size_t>(i) + 1; }));
        std::lock_guard lock(r.mutex);
        const bool right = r.frames.back().format.pixel == format;
        if (!right) std::printf("    %s became %s\n", code.c_str(), toString(r.frames.back().format.pixel));
        CHECK(right);
    }
    r.frames.clear();
}

TEST(cameras_can_only_offer_web_pages) {
    Harness h;
    Recorder r;
    auto receiver = NdiReceiver::create(h.runtime, optionsFor("CAM (1)"), r);
    const auto offered = [&](const std::string& address) {
        h.fake->setWebControl(address);
        return eventually([&] { return receiver->health().webControlUrl == address; }, 300);
    };
    CHECK(offered("http://192.0.2.1:8080/setup"));
    CHECK(offered("HTTPS://camera.example/"));
    CHECK(offered("http://camera.example/" + std::string(1000, 'x')));
    for (const std::string& address : std::vector<std::string>{"file:///sdcard/x.html", "tel:112", "intent://x#Intent;end", "javascript:alert(1)", "//camera.example/", "http",
                                                               "https:", "http://camera.example/" + std::string(1'000'000, 'x')}) {
        CHECK(!offered(address));
        CHECK_EQ(receiver->health().webControlUrl, std::string());
        CHECK(offered("http://camera.example/"));
    }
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

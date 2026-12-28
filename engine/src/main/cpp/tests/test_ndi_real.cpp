// The receiver against a genuine NDI runtime, over loopback. Skipped unless LP_NDI_RUNTIME is set.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "core/base/clock.h"
#include "core/ndi/finder.h"
#include "core/ndi/ndi_config.h"
#include "core/ndi/ndi_receiver.h"
#include "core/video/test_pattern.h"
#include "tests/ndi_sender.h"
#include "tests/testing.h"

using namespace lp;
using lptest::NdiSender;

namespace {

struct Seen {
    VideoFormat format;
    ColorDescription color;
    bool colorFromMetadata;
    int64_t timestamp, arrival, interval;
    std::vector<uint8_t> firstRows;
};

struct Recorder : StreamListener {
    void onVideoFrame(VideoFrame f) override {
        std::lock_guard lock(mutex);
        const auto bytes = static_cast<std::size_t>(f.format.strideBytes) * 2;
        frames.push_back({f.format, f.color, f.colorFromMetadata, f.timestamp100ns, f.arrivalNs, f.intervalNs(), {f.data, f.data + bytes}});
    }
    void onAudioBlock(const AudioBlock& b) override {
        std::lock_guard lock(mutex);
        audioSamples += b.samples;
        channels = b.channels;
    }
    void onMetadata(std::string_view xml) override {
        std::lock_guard lock(mutex);
        metadata.emplace_back(xml);
    }
    std::size_t count() {
        std::lock_guard lock(mutex);
        return frames.size();
    }
    std::mutex mutex;
    std::vector<Seen> frames;
    int64_t audioSamples = 0;
    int channels = 0;
    std::vector<std::string> metadata;
};

std::shared_ptr<NdiRuntime> runtime() {
    static auto loaded = NdiRuntime::load({lptest::realRuntimePath()});
    REQUIRE(loaded.runtime != nullptr);
    return loaded.runtime;
}

NDIlib_video_frame_v2_t videoFrame(std::vector<uint8_t>& pixels, int w, int h, NDIlib_FourCC_video_type_e fourCC, int stride) {
    NDIlib_video_frame_v2_t v;
    v.xres = w;
    v.yres = h;
    v.FourCC = fourCC;
    v.frame_rate_N = 60;
    v.frame_rate_D = 1;
    v.p_data = pixels.data();
    v.line_stride_in_bytes = stride;
    return v;
}

/// Sends at 60 fps until the receiver has `wanted` frames.
bool stream(NdiSender& sender, Recorder& r, std::size_t wanted, const std::function<void(int)>& send, int limitMs = 8000) {
    const int64_t start = nowNs();
    for (int i = 0; nowNs() - start < limitMs * kNsPerMs; ++i) {
        send(i);
        if (r.count() >= wanted) return true;
        std::this_thread::sleep_for(std::chrono::microseconds(16'667));
    }
    (void)sender;
    return false;
}

}  // namespace

TEST(real_discovery_finds_a_local_sender) {
    auto rt = runtime();
    NdiSender sender("discovery");
    Finder::Options options;
    options.showLocalSources = true;
    Finder finder(rt, options, [](const auto&) {});
    const int64_t start = nowNs();
    bool found = false;
    while (!found && nowNs() - start < 8 * kNsPerSec) {
        for (const NdiSource& s : finder.current()) found = found || s.name == sender.name;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(found);
}

TEST(real_discovery_knows_groups) {
    auto rt = runtime();
    NdiSender sender("groups", false, "studio 1");
    const auto finds = [&](const std::string& typed, int64_t patienceNs) {
        Finder::Options options;
        options.showLocalSources = true;
        options.groups = normalizeGroupList(typed);
        Finder finder(rt, options, [](const auto&) {});
        const int64_t start = nowNs();
        while (nowNs() - start < patienceNs) {
            for (const NdiSource& s : finder.current()) {
                if (s.name == sender.name) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    };
    CHECK(finds("studio 1", 8 * kNsPerSec));
    CHECK(finds(" cameras , Studio 1 ,", 8 * kNsPerSec));
    CHECK(!finds("cameras", 2 * kNsPerSec));
    CHECK(!finds("", 2 * kNsPerSec));
}

TEST(real_video_arrives_in_the_expected_layouts) {
    auto rt = runtime();
    NdiSender sender("layouts");
    for (auto precision : {NdiReceiver::Precision::Best, NdiReceiver::Precision::Fastest}) {
        const bool best = precision == NdiReceiver::Precision::Best;
        for (bool alpha : {false, true}) {
            Recorder r;
            NdiReceiver::Options o;
            o.source = {sender.name, sender.url};
            o.precision = precision;
            auto receiver = NdiReceiver::create(rt, o, r);
            REQUIRE(receiver != nullptr);
            const int w = 1280, h = 720;
            std::vector<uint8_t> pixels(static_cast<std::size_t>(w * h * 3), 0x80);
            for (std::size_t i = 1; i < static_cast<std::size_t>(w * h * 2); i += 2) pixels[i] = 180;  // Luma.
            REQUIRE(stream(sender, r, 10, [&](int) {
                sender.video(videoFrame(pixels, w, h, alpha ? NDIlib_FourCC_video_type_UYVA : NDIlib_FourCC_video_type_UYVY, w * 2));
            }));
            std::lock_guard lock(r.mutex);
            const Seen& f = r.frames.back();
            CHECK_EQ(f.format.pixel, best ? (alpha ? PixelFormat::PA16 : PixelFormat::P216) : (alpha ? PixelFormat::UYVA : PixelFormat::UYVY));
            CHECK_EQ(f.format.width, w);
            CHECK_EQ(f.format.height, h);
            CHECK_NEAR(f.firstRows[1], 180, 2);
            CHECK(!f.colorFromMetadata);
        }
    }
}

TEST(real_hdr_metadata_reaches_the_frame) {
    auto rt = runtime();
    NdiSender sender("hdr");
    Recorder r;
    NdiReceiver::Options o;
    o.source = {sender.name, sender.url};
    auto receiver = NdiReceiver::create(rt, o, r);
    std::vector<uint8_t> pixels(testPatternBytes(TestPattern::Hdr));
    drawTestPattern(TestPattern::Hdr, 0, pixels.data());
    REQUIRE(stream(sender, r, 10, [&](int) {
        auto v = videoFrame(pixels, 1920, 1080, NDIlib_FourCC_video_type_P216, 3840);
        v.p_metadata = "<ndi_color_info primaries=\"bt_2020\" transfer=\"bt_2100_pq\" matrix=\"bt_2020\"/>";
        sender.video(v);
    }));
    std::lock_guard lock(r.mutex);
    CHECK(r.frames.back().colorFromMetadata);
    CHECK(r.frames.back().color == (ColorDescription{Matrix::Bt2020, Transfer::Pq, Primaries::Bt2020}));
    CHECK_EQ(r.frames.back().format.pixel, PixelFormat::P216);
}

TEST(real_interlaced_video_arrives_as_timed_fields) {
    auto rt = runtime();
    NdiSender sender("interlaced");
    Recorder r;
    NdiReceiver::Options o;
    o.source = {sender.name, sender.url};
    auto receiver = NdiReceiver::create(rt, o, r);
    const int w = 1920, h = 1080;
    std::vector<uint8_t> pixels(static_cast<std::size_t>(w * h * 2), 0x80);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) pixels[static_cast<std::size_t>((y * w + x) * 2 + 1)] = y % 2 ? 200 : 60;
    }
    const int64_t start = nowNs();
    while (r.count() < 40 && nowNs() - start < 8 * kNsPerSec) {
        auto v = videoFrame(pixels, w, h, NDIlib_FourCC_video_type_UYVY, w * 2);
        v.frame_rate_N = 30000;
        v.frame_rate_D = 1001;
        v.frame_format_type = NDIlib_frame_format_type_interleaved;
        sender.video(v);
        std::this_thread::sleep_for(std::chrono::microseconds(33'367));
    }
    std::lock_guard lock(r.mutex);
    REQUIRE(r.frames.size() >= 40);
    int alternations = 0;
    for (std::size_t i = 10; i < r.frames.size(); ++i) {
        const Seen& f = r.frames[i];
        CHECK_EQ(f.format.height, h / 2);
        CHECK_EQ(f.format.pictureHeight(), h);
        CHECK(f.format.isField());
        CHECK_NEAR(f.firstRows[1], f.format.field == FieldMode::Field1 ? 200 : 60, 12);
        CHECK_NEAR(static_cast<double>(f.interval), 16'683'333, 2);
        alternations += f.format.field != r.frames[i - 1].format.field;
        std::printf("    field %d timestamp +%.2f ms, arrival +%.2f ms\n", static_cast<int>(f.format.field) - 2,
                    static_cast<double>(f.timestamp - r.frames[i - 1].timestamp) / 1e4, nsToMs(f.arrival - r.frames[i - 1].arrival));
        if (i > 18) break;
    }
    CHECK_EQ(alternations, 10);
}

TEST(real_audio_metadata_and_tally) {
    auto rt = runtime();
    NdiSender sender("audio");
    Recorder r;
    NdiReceiver::Options o;
    o.source = {sender.name, sender.url};
    auto receiver = NdiReceiver::create(rt, o, r);
    CHECK(sender.connections(5000) > 0);
    receiver->setTally(true, false);
    std::vector<float> planar(static_cast<std::size_t>(480 * 4), 0.1f);
    const int64_t start = nowNs();
    int sent = 0;
    while (nowNs() - start < 1500 * kNsPerMs) {
        NDIlib_audio_frame_v3_t a;
        a.sample_rate = 48000;
        a.no_channels = 4;
        a.no_samples = 480;
        a.p_data = reinterpret_cast<uint8_t*>(planar.data());
        a.channel_stride_in_bytes = 480 * 4;
        sender.audio(a);
        if (sent++ % 10 == 0) sender.metadata("<hello from=\"test\"/>");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(sender.tally().on_program);
    std::lock_guard lock(r.mutex);
    CHECK(r.audioSamples > 48000 / 2);
    CHECK_EQ(r.channels, 4);
    bool hello = false;
    for (const std::string& m : r.metadata) hello = hello || m.find("<hello") != std::string::npos;
    CHECK(hello);
}

TEST(real_tally_is_told_to_whoever_connects) {
    auto rt = runtime();
    NdiSender sender("tally");
    const auto connect = [&](Recorder& r) {
        NdiReceiver::Options o;
        o.source = {sender.name, sender.url};
        return NdiReceiver::create(rt, o, r);
    };
    const auto hears = [](Recorder& r, const std::string& what) {
        const int64_t start = nowNs();
        while (nowNs() - start < 5 * kNsPerSec) {
            {
                std::lock_guard lock(r.mutex);
                if (!r.metadata.empty() && r.metadata.back() == "<ndi_tally_echo " + what + "/>") return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    const std::string onAir = "on_program=\"true\" on_preview=\"false\"", off = "on_program=\"false\" on_preview=\"false\"";
    Recorder a, b, c;
    auto first = connect(a);
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    CHECK(a.metadata.empty());  // Nobody has said anything about it yet, and that is not told to anyone.
    first->setTally(true, false);
    CHECK(hears(a, onAir));
    auto second = connect(b);
    CHECK(hears(b, onAir));
    first.reset();
    CHECK(hears(b, off));
    second.reset();
    auto third = connect(c);
    CHECK(hears(c, off));
}

TEST(real_camera_hears_the_last_command) {
    auto rt = runtime();
    NdiSender camera("camera");
    camera.introduce("<ndi_capabilities ntk_ptz=\"true\" web_control=\"http://192.0.2.1/\"/>");
    for (int round = 0; round < 5; ++round) {
        Recorder r;
        NdiReceiver::Options o;
        o.source = {camera.name, camera.url};
        auto receiver = NdiReceiver::create(rt, o, r);
        const int64_t start = nowNs();
        while (!receiver->health().ptzSupported && nowNs() - start < 5 * kNsPerSec) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        REQUIRE(receiver->health().ptzSupported);
        CHECK_EQ(receiver->health().webControlUrl, std::string("http://192.0.2.1/"));

        const auto hears = [&](const std::string& what) {
            const int64_t since = nowNs();
            while (nowNs() - since < 2 * kNsPerSec) {
                const std::string xml = camera.hear(200);
                if (!xml.empty()) std::printf("    after %.1f ms: %s\n", nsToMs(nowNs() - since), xml.c_str());
                if (xml.find(what) != std::string::npos) return true;
            }
            return false;
        };
        CHECK(receiver->sendPtz({PtzCommand::Kind::ZoomSpeed, 0.5f}));
        CHECK(hears("zoom_speed=\"0.5"));
        // Stopping it is the last thing that happens before the connection is closed.
        CHECK(receiver->sendPtz({PtzCommand::Kind::ZoomSpeed, 0}));
        receiver.reset();
        CHECK(hears("zoom_speed=\"0.0"));
    }
}

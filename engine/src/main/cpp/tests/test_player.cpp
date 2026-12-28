#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "core/engine/player.h"
#include "core/engine/reception_monitor.h"
#include "core/video/test_pattern.h"
#include "tests/fake_ndi/fake_ndi_harness.h"

using namespace lp;
using lptest::eventually;

namespace {

/// Stands in for the renderer.
struct FakeSink : FrameSink {
    struct Seen {
        int width, height;
        FieldMode field;
        int64_t arrivalNs, dueNs;
        FrameRate rate;
    };
    void submit(VideoFrame f, int64_t dueNs) override {
        std::lock_guard lock(mutex);
        seen.push_back({f.format.width, f.format.height, f.format.field, f.arrivalNs, dueNs, f.rate});
        latest = std::move(f);  // Holds on to one frame, like the real thing.
    }
    void clear() override {
        std::lock_guard lock(mutex);
        latest = {};
        seen.clear();
        ++clears;
    }
    void releasePending() override {
        std::lock_guard lock(mutex);
        latest = {};
    }
    std::size_t count() {
        std::lock_guard lock(mutex);
        return seen.size();
    }
    std::mutex mutex;
    std::vector<Seen> seen;
    VideoFrame latest;
    int clears = 0;
};

struct Rig {
    lptest::FakeNdiHarness ndi;  // First, so that it checks the books after everything else is gone.
    FakeSink sink;
    AudioPipeline audio{48000};
    std::mutex mutex;
    std::string location;
    std::atomic<int> changes{0};
    std::atomic<bool> haveRuntime{true};
    std::unique_ptr<Player> player;

    explicit Rig(int64_t renewAfterNs = 10 * kNsPerSec) {
        Player::Host host;
        host.runtime = [this] { return haveRuntime ? ndi.runtime : nullptr; };
        host.locate = [this](const std::string&) {
            std::lock_guard lock(mutex);
            return location;
        };
        host.changed = [this] { ++changes; };
        host.renewAfterNs = renewAfterNs;
        player = std::make_unique<Player>(host, sink, audio);
    }
    ~Rig() {
        player.reset();
        sink.clear();
    }
    void moveTo(const std::string& url) {
        std::lock_guard lock(mutex);
        location = url;
    }
    bool reaches(PlayerState state, int timeoutMs = 3000) {
        const bool ok = eventually([&] { return player->info().state == state; }, timeoutMs);
        if (!ok) std::printf("    state is %s, expected %s\n", toString(player->info().state), toString(state));
        return ok;
    }
    /// Sends frames at 60 per second until `done`.
    bool feedUntil(const std::function<bool()>& done, int timeoutMs = 3000, FakeVideoFrame frame = {}) {
        const int64_t deadline = nowNs() + timeoutMs * kNsPerMs;
        while (nowNs() < deadline) {
            if (done()) return true;
            frame.timestamp = nowNs() / 100;
            ndi.fake->pushVideo(frame);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        return done();
    }
    bool goLive() {
        ndi.fake->setConnected(true);
        return feedUntil([&] { return player->info().state == PlayerState::Live; });
    }
};

const NdiSource kCamera = {"STUDIO (Camera 1)", "10.0.0.5:5961"};

}  // namespace

// ---------------------------------------------------------------------------------------------------------

TEST(monitor_tells_network_from_device) {
    ReceptionMonitor m;
    int64_t now = 0, total = 0, dropped = 0;
    using V = ReceptionMonitor::Verdict;
    V v = V::Good;
    const auto run = [&](double seconds, double lossRatio, int queue) {
        for (int i = 0; i < static_cast<int>(seconds * 5); ++i) {
            now += 200 * kNsPerMs;
            total += 12;
            dropped = static_cast<int64_t>(static_cast<double>(dropped) + 12 * lossRatio + 0.5 * (lossRatio > 0));
            v = m.add(now, total, dropped, queue);
        }
    };
    run(1, 0.5, 0);
    CHECK(v == V::Good);  // Too early to say.
    m.reset();
    run(8, 0, 0);
    CHECK(v == V::Good);
    run(8, 0.2, 0);
    CHECK(v == V::SlowNetwork);
    CHECK(m.lossRatio() > 0.1);
    run(8, 0, 0);
    CHECK(v == V::Good);  // It recovers.
    run(8, 0.2, 5);
    CHECK(v == V::SlowDevice);
    run(8, 0, 4);
    CHECK(v == V::SlowDevice);  // Always behind, even if nothing is lost yet.
    // Counters that start over belong to a new connection.
    total = dropped = 0;
    run(1, 0.5, 5);
    CHECK(v == V::Good);
}

TEST(pacer_spaces_fields_evenly) {
    FramePacer pacer;
    std::vector<int64_t> dues;
    const int64_t frameNs = 33'366'667, fieldNs = frameNs / 2;
    std::mt19937 rng(5);
    for (int i = 0; i < 300; ++i) {
        for (int field = 0; field < 2; ++field) {
            VideoFrame f;
            f.format = {PixelFormat::UYVY, 64, 18, 128, field ? FieldMode::Field1 : FieldMode::Field0};
            f.rate = {30000, 1001};
            // As the runtime delivers them: together, with the second stamped a whole frame late.
            f.timestamp100ns = (1'000'000'000'000 + i * frameNs + field * frameNs) / 100;
            f.arrivalNs = 5'000'000'000 + i * frameNs + field * 800'000 + static_cast<int64_t>(rng() % 1'500'000);
            const int64_t due = pacer.schedule(f);
            CHECK(due >= f.arrivalNs);
            if (i > 200) dues.push_back(due);
        }
    }
    for (std::size_t i = 1; i < dues.size(); ++i) CHECK_NEAR(static_cast<double>(dues[i] - dues[i - 1]) / 1e6, static_cast<double>(fieldNs) / 1e6, 0.6);
    CHECK(pacer.delayMs() < 5);  // The fields' odd time stamps are not mistaken for jitter.
}

TEST(player_plays_the_built_in_patterns) {
    Rig rig;
    CHECK(rig.player->info().state == PlayerState::Idle);
    rig.haveRuntime = false;  // They must not need one.
    rig.player->open({"Test pattern", testPatternUrl(TestPattern::Motion)});
    CHECK(rig.reaches(PlayerState::Live));
    CHECK(eventually([&] { return rig.sink.count() > 20 && rig.player->info().audioChannels == 2; }));
    const PlayerInfo info = rig.player->info();
    CHECK_EQ(info.format.width, 1920);
    CHECK_NEAR(info.rate.hz(), 60, 0.1);
    std::vector<float> out(960);
    rig.audio.render(out.data(), 480);
    rig.player->close();
    CHECK(rig.reaches(PlayerState::Idle));
    CHECK(!rig.player->info().hasVideo);
    CHECK_EQ(rig.sink.count(), 0u);
}

TEST(player_recognises_3d_by_the_picture) {
    Rig rig;
    const auto content = [&] { return rig.player->info().content; };
    rig.player->open({"Nothing to tell from the name", testPatternUrl(TestPattern::Stereo)});
    CHECK(eventually([&] { return content().layout == StereoLayout::SideBySide; }, 10000));
    CHECK(content().reason == ContentGuess::Reason::Picture);
    // That was about the other source.
    rig.player->open({"Nothing to tell from this one either", testPatternUrl(TestPattern::Motion)});
    CHECK(eventually([&] { return rig.player->info().hasVideo && content().layout == StereoLayout::Mono; }));
    std::this_thread::sleep_for(std::chrono::seconds(2));
    CHECK(content().layout == StereoLayout::Mono);
}

TEST(player_goes_live_with_the_first_frame) {
    Rig rig;
    rig.player->open(kCamera);
    CHECK(rig.reaches(PlayerState::Connecting));
    CHECK(eventually([&] { return rig.ndi.fake->liveReceivers() == 1; }));
    CHECK_EQ(rig.ndi.fake->lastReceiver().sourceName, kCamera.name);
    CHECK_EQ(rig.ndi.fake->lastReceiver().sourceUrl, kCamera.url);
    rig.ndi.fake->setConnected(true);
    rig.ndi.fake->pushVideo({});
    const int64_t start = nowNs();
    CHECK(rig.reaches(PlayerState::Live));
    CHECK(nowNs() - start < 100 * kNsPerMs);
    CHECK_EQ(rig.sink.count(), 1u);
    CHECK_EQ(rig.sink.seen[0].dueNs, 0);  // Real time: no waiting.
    CHECK(rig.changes > 0);
}

TEST(player_reports_a_stall_and_recovers) {
    Rig rig;
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    CHECK(rig.reaches(PlayerState::Stalled, 4000));  // Still connected, but silent.
    CHECK(rig.player->info().hasVideo);
    rig.ndi.fake->pushVideo({});
    CHECK(rig.reaches(PlayerState::Live));
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 1);
    CHECK_EQ(rig.sink.clears, 1);  // Only when opening: the last picture stays up throughout.
}

TEST(player_picks_a_lost_source_up_again) {
    Rig rig;
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    rig.ndi.fake->setConnected(false);
    CHECK(rig.reaches(PlayerState::Reconnecting, 5000));
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 1);  // The runtime gets the first chance.
    REQUIRE(rig.goLive());
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 1);
}

TEST(player_follows_a_source_that_moved) {
    Rig rig;
    rig.moveTo("10.0.0.5:5961");
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    rig.ndi.fake->setConnected(false);
    rig.moveTo("10.0.0.77:5962");
    CHECK(eventually([&] { return rig.ndi.fake->receiversCreated() == 2; }, 6000));
    CHECK_EQ(rig.ndi.fake->lastReceiver().sourceUrl, "10.0.0.77:5962");
    CHECK(rig.player->info().state == PlayerState::Reconnecting);
    CHECK_EQ(rig.player->info().reconnects, 1);
    REQUIRE(rig.goLive());
}

TEST(player_renews_a_receiver_that_gets_nowhere) {
    Rig rig(300 * kNsPerMs);
    rig.player->open(kCamera);
    CHECK(eventually([&] { return rig.ndi.fake->receiversCreated() >= 3; }, 6000));
    CHECK(rig.player->info().state == PlayerState::Connecting);
    CHECK_EQ(rig.ndi.fake->liveReceivers(), 1);
    REQUIRE(rig.goLive());
}

TEST(player_switches_sources_cleanly) {
    Rig rig;
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    rig.player->open({"OB VAN (Stage SBS)", "10.0.0.9:5961"});
    CHECK(eventually([&] { return rig.ndi.fake->receiversCreated() == 2; }));
    CHECK(eventually([&] { return rig.player->info().source.name == "OB VAN (Stage SBS)"; }));
    CHECK(!rig.player->info().hasVideo);
    CHECK(rig.player->info().content.layout == StereoLayout::SideBySide);  // From the name alone.
    CHECK_EQ(rig.sink.count(), 0u);
    FakeVideoFrame wide;
    wide.width = 128;
    CHECK(rig.feedUntil([&] { return rig.player->info().format.width == 128; }, 3000, wide));
    // Reopening what is already open starts afresh too: it is what people do when something looks wrong.
    rig.player->open({"OB VAN (Stage SBS)", "10.0.0.9:5961"});
    CHECK(eventually([&] { return rig.ndi.fake->receiversCreated() == 3; }));
}

TEST(player_applies_options) {
    Rig rig;
    PlaybackOptions o;
    rig.player->setOptions(o);
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    CHECK_EQ(rig.ndi.fake->lastReceiver().colorFormat, lptest::FakeNdiHarness::kColorFormatBest444);
    CHECK(rig.ndi.fake->lastReceiver().allowFields);
    CHECK_EQ(rig.player->stats().pacingDelayMs, 0);  // Nobody is waiting, whatever the pacer has in mind.

    o.smooth = true;
    o.tallyPreview = true;
    rig.player->setOptions(o);
    CHECK(eventually([&] { return rig.ndi.fake->tally() == std::pair(false, true); }));
    CHECK(rig.feedUntil([&] { std::lock_guard l(rig.sink.mutex); return !rig.sink.seen.empty() && rig.sink.seen.back().dueNs != 0; }));
    // As from a network, where frames are sent at even intervals but do not arrive like that.
    const int64_t start = nowNs() / 100;
    for (int i = 0; i < 200 && rig.player->stats().pacingDelayMs == 0; ++i) {
        FakeVideoFrame frame;
        frame.timestamp = start + i * 80'000;
        rig.ndi.fake->pushVideo(frame);
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 2 ? 4 : 12));
    }
    CHECK(rig.player->stats().pacingDelayMs > 0);
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 1);  // Neither needs a new connection.

    const std::size_t before = rig.sink.count();
    o.precision = PlaybackOptions::Precision::Fastest;
    o.preview = true;
    rig.player->setOptions(o);
    CHECK(eventually([&] { return rig.ndi.fake->receiversCreated() == 2; }));
    CHECK_EQ(rig.ndi.fake->lastReceiver().colorFormat, static_cast<int>(NDIlib_recv_color_format_fastest));
    CHECK_EQ(rig.ndi.fake->lastReceiver().bandwidth, static_cast<int>(NDIlib_recv_bandwidth_lowest));
    CHECK(eventually([&] { return rig.ndi.fake->tally() == std::pair(false, true); }));
    CHECK(rig.sink.count() >= before);  // The picture was not cleared.
    CHECK(rig.player->info().hasVideo);
}

TEST(player_does_not_believe_a_wrong_frame_rate) {
    Rig rig;
    rig.player->open({"CAM", "10.0.0.5:5961"});
    rig.ndi.fake->setConnected(true);
    // 60 per second, with what the library presets.
    FakeVideoFrame frame;
    frame.rateN = 30000;
    frame.rateD = 1001;
    const int64_t start = nowNs() / 100;
    for (int i = 0; i < 100; ++i) {
        frame.timestamp = start + i * 10'000'000LL / 60;
        rig.ndi.fake->pushVideo(frame);
        if (i == 0) CHECK(eventually([&] { return rig.player->info().rate == FrameRate{30000, 1001}; }));
    }
    CHECK(eventually([&] { return rig.player->info().rate == FrameRate{60, 1}; }));

    // What it knows about a source survives a new connection to it, but not the change to another one.
    const auto rateOfNextFrame = [&] {
        rig.player->settle();
        const std::size_t before = rig.sink.count();
        frame.timestamp += 5'000'000;
        rig.ndi.fake->pushVideo(frame);
        REQUIRE(eventually([&] { return rig.sink.count() > before; }));
        std::lock_guard lock(rig.sink.mutex);
        return rig.sink.seen.back().rate;
    };
    PlaybackOptions options;
    options.preview = true;
    rig.player->setOptions(options);
    CHECK_EQ(rateOfNextFrame(), (FrameRate{60, 1}));
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 2);
    rig.player->open({"ANOTHER", "10.0.0.6:5961"});
    CHECK_EQ(rateOfNextFrame(), (FrameRate{30000, 1001}));

    // Now it takes between 14 and 22 ms, like a game. There is no right rate for that.
    std::mt19937 rng(3);
    for (int i = 0; i < 300; ++i) {
        frame.timestamp += std::uniform_int_distribution<int64_t>(140'000, 220'000)(rng);
        rig.ndi.fake->pushVideo(frame);
    }
    CHECK(eventually([&] { return rig.player->info().rate == FrameRate{}; }));
}

TEST(player_steps_down_when_the_device_is_too_slow) {
    Rig rig;
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    rig.ndi.fake->setQueued(5);
    CHECK(rig.feedUntil([&] { return rig.ndi.fake->receiversCreated() == 2; }, 8000));
    CHECK_EQ(rig.ndi.fake->lastReceiver().colorFormat, static_cast<int>(NDIlib_recv_color_format_fastest));
    CHECK(eventually([&] { return rig.player->info().reducedPrecision; }));
    // Once is enough: it must not keep reconnecting if that did not help.
    rig.feedUntil([] { return false; }, 5000);
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 2);
    CHECK(rig.player->info().reception == ReceptionMonitor::Verdict::SlowDevice);
}

TEST(player_waits_for_a_runtime) {
    Rig rig;
    rig.haveRuntime = false;
    rig.player->open(kCamera);
    CHECK(rig.reaches(PlayerState::Failed));
    CHECK_EQ(rig.player->info().error, "runtime");
    rig.haveRuntime = true;
    rig.player->retry();
    CHECK(rig.reaches(PlayerState::Connecting));
    REQUIRE(rig.goLive());
    rig.player->retry();  // While live this must change nothing.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_EQ(rig.ndi.fake->receiversCreated(), 1);
}

TEST(player_retries_when_no_receiver_can_be_made) {
    Rig rig;
    rig.ndi.fake->failNextReceivers(1);
    rig.player->open(kCamera);
    CHECK(rig.reaches(PlayerState::Failed));
    CHECK_EQ(rig.player->info().error, "receiver");
    CHECK(rig.reaches(PlayerState::Connecting, 4000));
    REQUIRE(rig.goLive());
}

TEST(player_pauses_and_resumes) {
    Rig rig;
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    rig.player->setActive(false);
    CHECK(rig.reaches(PlayerState::Paused));
    CHECK_EQ(rig.ndi.fake->liveReceivers(), 0);
    CHECK(rig.player->info().hasVideo);
    rig.player->hold();  // The engine restarting the runtime must not wake a paused player.
    rig.player->release();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(rig.player->info().state == PlayerState::Paused);
    CHECK_EQ(rig.ndi.fake->liveReceivers(), 0);
    rig.player->setActive(true);
    REQUIRE(rig.goLive());
    rig.player->hold();
    rig.player->settle();
    CHECK_EQ(rig.ndi.fake->liveReceivers(), 0);  // Including any held by a frame that was never shown.
    CHECK_EQ(rig.ndi.fake->outstandingFrames(), 0);
    rig.player->release();
    REQUIRE(rig.goLive());
}

TEST(player_passes_on_ptz_and_tally) {
    Rig rig;
    rig.ndi.fake->setPtzSupported(true);
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    CHECK(eventually([&] { return rig.player->info().ptz; }));
    PtzCommand c;
    c.x = 0.5f;
    rig.player->sendPtz(c);
    CHECK(eventually([&] { return rig.ndi.fake->ptzLog().size() == 1; }));
    rig.ndi.fake->pushMetadata("<ndi_tally_echo on_program=\"true\" on_preview=\"false\"/>");
    CHECK(eventually([&] { return rig.player->info().onProgram; }));
    rig.ndi.fake->pushMetadata("<ndi_tally_echo on_program=\"false\" on_preview=\"true\"/>");
    CHECK(eventually([&] { return !rig.player->info().onProgram && rig.player->info().onPreview; }));
}

TEST(player_forgets_tally_with_the_connection) {
    const char* const kOnAir = "<ndi_tally_echo on_program=\"true\" on_preview=\"false\"/>";
    Rig rig;
    const auto onAir = [&] { return rig.player->info().onProgram; };
    const auto feedFor = [&](int ms) { rig.feedUntil([] { return false; }, ms); };
    rig.player->open(kCamera);
    // The runtime may count a connection after its first words and pictures have arrived.
    rig.ndi.fake->pushMetadata(kOnAir);
    REQUIRE(rig.feedUntil([&] { return rig.player->info().state == PlayerState::Live; }));
    feedFor(500);
    rig.ndi.fake->setConnected(true);
    feedFor(500);
    CHECK(onAir());

    // A sender that is started again is back before anybody has missed the picture, and says nothing.
    rig.ndi.fake->setConnected(false);
    CHECK(eventually([&] { return !onAir(); }));
    CHECK(rig.player->info().state == PlayerState::Live);
    rig.ndi.fake->setConnected(true);
    feedFor(500);
    CHECK(!onAir());

    // The same if it is the receiver that starts again.
    rig.ndi.fake->pushMetadata(kOnAir);
    REQUIRE(eventually(onAir));
    PlaybackOptions o;
    o.precision = PlaybackOptions::Precision::Fastest;
    rig.player->setOptions(o);
    CHECK(eventually([&] { return !onAir(); }));
}

TEST(player_stops_a_camera_before_leaving_it) {
    Rig rig;
    rig.ndi.fake->setPtzSupported(true);
    rig.player->open(kCamera);
    REQUIRE(rig.goLive());
    const auto log = [&] { return rig.ndi.fake->ptzLog(); };
    using Kind = PtzCommand::Kind;

    // The hand is still on the controls when somebody opens another source.
    rig.player->sendPtz({Kind::ZoomSpeed, 0.5f});
    rig.player->sendPtz({Kind::PanTiltSpeed, -1, 0.25f});
    REQUIRE(eventually([&] { return log().size() == 2; }));
    rig.player->open({"STUDIO (Camera 2)", "10.0.0.5:5962"});
    REQUIRE(eventually([&] { return log().size() == 4; }));
    CHECK_EQ(log()[2], std::string("zoom 0.000000"));
    CHECK_EQ(log()[3], std::string("panTilt 0.000000 0.000000"));

    // What has already been stopped needs no more stopping.
    REQUIRE(rig.goLive());
    rig.player->sendPtz({Kind::ZoomSpeed, 0.5f});
    REQUIRE(eventually([&] { return log().size() == 5; }));
    rig.player->sendPtz({Kind::ZoomSpeed, 0});
    REQUIRE(eventually([&] { return log().size() == 6; }));
    rig.player->setActive(false);
    REQUIRE(rig.reaches(PlayerState::Paused));
    CHECK_EQ(log().size(), 6u);

    // The same when everything ends.
    rig.player->setActive(true);
    REQUIRE(rig.goLive());
    rig.player->sendPtz({Kind::ZoomSpeed, -1});
    REQUIRE(eventually([&] { return log().size() == 7; }));
    rig.player.reset();
    REQUIRE(log().size() == 8);
    CHECK_EQ(log()[7], std::string("zoom 0.000000"));
}

TEST(player_steers_the_camera_that_was_meant) {
    Rig rig;
    rig.ndi.fake->setPtzSupported(true);
    rig.ndi.fake->setConnected(true);
    const NdiSource kOther = {"STUDIO (Camera 2)", "10.0.0.5:5962"};
    const auto steer = [&](float speed) { rig.player->sendPtz({PtzCommand::Kind::ZoomSpeed, speed}); };
    std::size_t before = 0;
    int reachedFirst = 0;
    for (int i = 0; i < 100; ++i) {
        // By the time the control thread gets to it, some of this may already be about a camera that has gone.
        rig.player->open(kCamera);
        if (i % 2) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        steer(0.25f);
        rig.player->open(kOther);
        steer(0.75f);
        REQUIRE(eventually([&] {
            const auto log = rig.ndi.fake->ptzLog();
            return log.size() > before && log.back() == "zoom 0.750000";
        }));
        before = rig.ndi.fake->ptzLog().size();
    }
    rig.player.reset();
    const auto log = rig.ndi.fake->ptzLog(), targets = rig.ndi.fake->ptzTargets();
    REQUIRE(log.size() == targets.size());
    bool moving = false;
    for (std::size_t i = 0; i < log.size(); ++i) {
        if (log[i] == "zoom 0.250000") CHECK_EQ(targets[i], kCamera.name), ++reachedFirst;
        if (log[i] == "zoom 0.750000") CHECK_EQ(targets[i], kOther.name);
        // Whatever has been set in motion is stopped before another one is.
        if (i > 0 && targets[i] != targets[i - 1]) CHECK(!moving);
        moving = log[i] != "zoom 0.000000";
    }
    CHECK(!moving);
    CHECK(reachedFirst > 0);
}

TEST(player_survives_everything_at_once) {
    Rig rig(100 * kNsPerMs);
    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;
    threads.emplace_back([&] {
        std::mt19937 rng(1);
        while (!stop) {
            FakeVideoFrame f;
            f.width = 2 * static_cast<int>(1 + rng() % 64);
            f.height = 2 * static_cast<int>(1 + rng() % 32);
            f.frameFormatType = static_cast<int>(rng() % 4);
            f.timestamp = nowNs() / 100;
            if (rng() % 8 == 0) f.metadata = "<ndi_color_info transfer=\"bt_2100_pq\"/>";
            rig.ndi.fake->pushVideo(f);
            rig.ndi.fake->pushAudio(rng() % 2 ? 48000 : 44100, 1 + static_cast<int>(rng() % 6), 400, 0.1f);
            if (rng() % 5 == 0) rig.ndi.fake->pushMetadata(rng() % 2 ? "<ndi_tally_echo on_program=\"true\"/>" : "<broken");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    threads.emplace_back([&] {
        std::mt19937 rng(2);
        while (!stop) {
            rig.ndi.fake->setConnected(rng() % 3 != 0);
            rig.ndi.fake->setQueued(static_cast<int>(rng() % 6));
            rig.moveTo(rng() % 2 ? "a:1" : "b:2");
            std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 30));
        }
    });
    threads.emplace_back([&] {
        std::vector<float> out(512);
        while (!stop) {
            rig.audio.render(out.data(), 256);
            rig.player->info();
            rig.player->stats();
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
    });
    std::mt19937 rng(3);
    const int64_t end = nowNs() + 2500 * kNsPerMs;
    while (nowNs() < end) {
        switch (rng() % 8) {
            case 0: rig.player->open(kCamera); break;
            case 1: rig.player->open({"Other", "10.0.0.6:5961"}); break;
            case 2: rig.player->close(); break;
            case 3: rig.player->setActive(rng() % 3 != 0); break;
            case 4: rig.player->hold(); rig.player->release(); break;
            case 5: rig.player->retry(); break;
            case 6: rig.player->sendPtz({}); break;
            default: {
                PlaybackOptions o;
                o.smooth = rng() % 2;
                o.preview = rng() % 4 == 0;
                o.audio = rng() % 4 != 0;
                o.precision = static_cast<PlaybackOptions::Precision>(rng() % 3);
                rig.player->setOptions(o);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 25));
    }
    stop = true;
    for (auto& t : threads) t.join();
    // Whatever happened, it can still be used.
    rig.player->setActive(true);
    rig.player->open(kCamera);
    CHECK(rig.goLive());
}

#include "core/engine/viewer.h"

#include <algorithm>
#include <utility>

#include "core/base/clock.h"

namespace lp {
namespace {

void write(JsonWriter& json, const char* name, const SampleWindow::Summary& s) {
    json.key(name).beginObject().field("p50", s.p50).field("p95", s.p95).field("max", s.max).endObject();
}

}  // namespace

Viewer::Viewer(int id, Player::Host host, RenderLoop::Config render, int audioRate) : id_(id), audio_(audioRate) {
    // The interface waits for the first picture before it opens the screen. The previous source's last frame
    // may still be on its way when a new one is opened; that one does not count.
    render.onShown = [this, inner = std::move(render.onShown), changed = host.changed](const RenderLoop::ShownFrame& f) {
        if (f.arrivalNs > clearedNs_ && !pictureShown_.exchange(true) && changed) changed();
        if (inner) inner(f);
    };
    renderer_ = std::make_unique<RenderLoop>(std::move(render));
    player_ = std::make_unique<Player>(std::move(host), static_cast<FrameSink&>(*this), audio_);
}

Viewer::~Viewer() = default;

void Viewer::submit(VideoFrame frame, int64_t dueNs) { renderer_->submit(std::move(frame), dueNs); }

void Viewer::clear() {
    clearedNs_ = nowNs();
    pictureShown_ = false;
    renderer_->clear();
}

void Viewer::releasePending() { renderer_->releasePending(); }

void Viewer::describe(JsonWriter& json) const {
    const PlayerInfo info = player_->info();
    json.beginObject();
    json.field("id", id_);
    json.field("state", toString(info.state));
    json.field("error", info.error);
    json.key("source").beginObject().field("name", info.source.name).field("url", info.source.url).endObject();
    json.field("reconnects", info.reconnects);
    json.field("shown", pictureShown_.load());
    if (info.hasVideo) {
        const int height = info.format.pictureHeight();
        json.key("video").beginObject();
        json.field("width", info.format.width).field("height", height);
        json.field("fps", info.rate.hz()).field("interlaced", info.format.field != FieldMode::Progressive);
        json.field("pixel", toString(info.format.pixel)).field("bits", info.format.bitDepth()).field("alpha", info.format.hasAlpha());
        json.field("matrix", toString(info.color.matrix)).field("transfer", toString(info.color.transfer));
        json.field("primaries", toString(info.color.primaries)).field("hdr", info.color.isHdr());
        json.field("declared", info.colorFromMetadata);
        json.key("content").beginObject();
        json.field("layout", static_cast<int>(info.content.layout)).field("projection", static_cast<int>(info.content.projection));
        json.field("reason", static_cast<int>(info.content.reason)).endObject();
        // How wide one eye's picture is relative to its height, for each way the frame might be packed.
        json.key("aspect").beginArray();
        for (const StereoLayout layout : {StereoLayout::Mono, StereoLayout::SideBySide, StereoLayout::TopBottom}) {
            json.value(static_cast<double>(eyeAspectRatio(info.format.width, height, info.pictureAspect, layout)));
        }
        json.endArray().endObject();
    }
    if (info.audioChannels > 0) {
        json.key("audio").beginObject().field("rate", info.audioRate).field("channels", info.audioChannels).endObject();
    }
    json.field("onProgram", info.onProgram).field("onPreview", info.onPreview);
    json.field("ptz", info.ptz).field("webControl", info.webControlUrl);
    json.field("reception", static_cast<int>(info.reception)).field("reducedPrecision", info.reducedPrecision);
    json.endObject();
}

std::string Viewer::statsJson() {
    const PlayerStats p = player_->stats();
    const RenderStats r = renderer_->stats();
    const AudioPipeline::Stats a = audio_.stats();
    JsonWriter json;
    json.beginObject();
    json.field("receivedFps", p.receivedPerSecond).field("shownFps", r.shownPerSecond);
    json.field("received", p.received).field("dropped", p.dropped).field("rejected", p.rejected);
    json.field("queued", p.queued).field("loss", p.lossRatio).field("uptime", p.uptimeSeconds);
    json.field("shown", r.shown).field("superseded", r.superseded);
    json.field("pacingDelayMs", p.pacingDelayMs);
    write(json, "jitterMs", p.arrivalJitterMs);
    write(json, "latencyMs", r.latencyMs);
    write(json, "uploadMs", r.uploadMs);
    write(json, "gpuMs", r.gpuMs);
    json.key("surface").beginObject();
    json.field("width", r.width).field("height", r.height).field("bits", r.bits);
    json.field("encoding", toString(r.encoding)).field("mailbox", r.mailbox).endObject();
    json.field("gpu", r.device).field("recoveries", r.recoveries).field("gpuError", r.lastError).field("gpuFailed", r.failed);
    json.key("audio").beginObject();
    json.field("playing", a.playing).field("rate", a.sampleRate).field("channels", a.channels);
    json.field("bufferedMs", a.bufferedMs).field("marginMs", a.marginMs).field("ppm", a.correctionPpm);
    json.field("underruns", a.underruns).field("left", static_cast<double>(a.peakLeft)).field("right", static_cast<double>(a.peakRight));
    json.endObject();
    json.endObject();
    return json.str();
}

}  // namespace lp

#include "core/engine/viewer.h"

#include <algorithm>
#include <utility>

#include "core/base/clock.h"

namespace lp {
namespace {

constexpr int64_t kNobodyListensNs = 200 * kNsPerMs;  // Far beyond the time between two requests of any output.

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

Viewer::~Viewer() {
    setAudioSink(nullptr);  // It calls renderAudio().
}

void Viewer::renderAudio(float* out, int frames) {
    const std::unique_lock lock(renderingAudio_, std::try_to_lock);
    if (!lock.owns_lock()) {
        std::fill_n(out, static_cast<std::size_t>(frames) * AudioPipeline::kOutputChannels, 0.0f);
        return;
    }
    const int64_t now = nowNs();
    if (now - audioRenderedNs_ > kNobodyListensNs) audio_.dropBacklog();
    audioRenderedNs_ = now;
    audio_.render(out, frames);
}

void Viewer::setAudioSink(std::unique_ptr<AudioSink> sink) {
    std::lock_guard lock(sinkMutex_);
    sink_.reset();  // The old one stops before the new one is in place.
    sink_ = std::move(sink);
}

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
        json.field("pixel", toString(info.format.pixel)).field("sampling", samplingOf(info.format.pixel)).field("bits", info.format.bitDepth()).field("alpha", info.format.hasAlpha());
        json.field("matrix", toString(info.color.matrix)).field("transfer", toString(info.color.transfer));
        json.field("primaries", toString(info.color.primaries)).field("hdr", info.color.isHdr());
        json.field("declared", info.colorFromMetadata);
        json.key("content").beginObject();
        json.field("layout", toString(info.content.layout)).field("projection", toString(info.content.projection));
        json.field("reason", toString(info.content.reason)).endObject();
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
    json.field("reception", toString(info.reception)).field("reducedPrecision", info.reducedPrecision);
    json.endObject();
}

std::string Viewer::settingsJson() const {
    const PlaybackOptions play = player_->options();
    const RenderOptions render = renderer_->options();
    const PictureSettings& p = render.picture;
    const AudioPipeline::Settings a = audio_.settings();
    const auto number = [](float f) { return static_cast<double>(f); };
    JsonWriter json;
    json.beginObject().key("playback").beginObject();
    json.field("precision", static_cast<int>(play.precision)).field("preview", play.preview).field("audio", play.audio);
    json.field("smooth", play.smooth).field("audioDelayMs", play.audioDelayMs);
    json.field("tallyProgram", play.tallyProgram).field("tallyPreview", play.tallyPreview).endObject();
    json.key("picture").beginObject();
    json.field("matrix", p.matrix ? toString(*p.matrix) : "auto").field("fullRange", p.fullRange);
    json.field("brightness", number(p.brightness)).field("contrast", number(p.contrast)).field("saturation", number(p.saturation));
    json.field("gamma", number(p.gamma)).field("sharpness", number(p.sharpness)).field("deinterlace", p.deinterlace);
    json.field("allowHdr", render.allowHdr).field("hdrPeakNits", number(p.hdrPeakNits));
    json.field("layout", toString(p.layout)).field("swapEyes", p.swapEyes);
    json.field("singleEye", p.singleEye).field("exactSize", p.exactSize).endObject();
    json.key("cutout").beginObject();
    json.field("useAlpha", p.useAlpha).field("opaque", p.opaque).field("key", p.key);
    json.key("color").beginArray().value(number(p.keyColor[0])).value(number(p.keyColor[1])).value(number(p.keyColor[2])).endArray();
    json.field("similarity", number(p.keySimilarity)).field("smoothness", number(p.keySmoothness)).field("spill", number(p.keySpill)).endObject();
    json.key("sound").beginObject();
    json.field("volume", number(a.volume)).field("muted", a.muted).field("channelMode", static_cast<int>(a.channels.mode));
    json.field("firstChannel", a.channels.first).field("reference", static_cast<int>(a.reference)).endObject();
    json.endObject();
    return json.str();
}

std::string Viewer::statsJson() {
    AudioSink::Stats sink;
    {
        std::lock_guard lock(sinkMutex_);
        if (sink_) sink = sink_->stats();
    }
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
    json.field("direct", sink.running).field("outputMs", sink.latencyMs).field("outputUnderruns", sink.underruns);
    json.field("outputPath", sink.path);
    json.endObject();
    json.endObject();
    return json.str();
}

}  // namespace lp

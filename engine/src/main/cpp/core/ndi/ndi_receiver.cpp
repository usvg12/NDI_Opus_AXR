#include "core/ndi/ndi_receiver.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/base/clock.h"
#include "core/base/log.h"
#include "core/ndi/ndi_config.h"
#include "core/ndi/xml_scan.h"

namespace lp {
namespace {

constexpr const char* kTag = "NdiReceiver";

// How long each capture call may block. NDI recommends a real timeout over polling; this one also bounds how
// long it takes to stop.
constexpr uint32_t kCaptureTimeoutMs = 100;

// NDI 6.4 brought these; the headers in third_party are older.
constexpr NdiVersion kNdi64{6, 4};
constexpr auto kColorFormatBest444 = static_cast<NDIlib_recv_color_format_e>(102);
constexpr uint32_t kFourCcNA48 = NDI_LIB_FOURCC('N', 'A', '4', '8');
constexpr uint32_t kFourCcNB48 = NDI_LIB_FOURCC('N', 'B', '4', '8');
constexpr uint32_t kFourCcNA4G = NDI_LIB_FOURCC('N', 'A', '4', 'G');
constexpr uint32_t kFourCcNB4G = NDI_LIB_FOURCC('N', 'B', '4', 'G');

// Senders may annotate only some frames, so colour information stays in force for a little while.
constexpr int64_t kColorInfoLifetimeNs = 500 * kNsPerMs;

class NdiFrameStorage final : public FrameStorage {
public:
    NdiFrameStorage(std::shared_ptr<ReceiverHandle> handle, const NDIlib_video_frame_v2_t& frame)
        : handle_(std::move(handle)), frame_(frame) {}
    ~NdiFrameStorage() override { handle_->api().recv_free_video_v2(handle_->get(), &frame_); }

private:
    const std::shared_ptr<ReceiverHandle> handle_;
    const NDIlib_video_frame_v2_t frame_;
};

std::optional<PixelFormat> toPixelFormat(NDIlib_FourCC_video_type_e fourCC) {
    switch (static_cast<uint32_t>(fourCC)) {
        case NDIlib_FourCC_video_type_UYVY: return PixelFormat::UYVY;
        case NDIlib_FourCC_video_type_UYVA: return PixelFormat::UYVA;
        case NDIlib_FourCC_video_type_P216: return PixelFormat::P216;
        case NDIlib_FourCC_video_type_PA16: return PixelFormat::PA16;
        case NDIlib_FourCC_video_type_NV12: return PixelFormat::NV12;
        case NDIlib_FourCC_video_type_I420: return PixelFormat::I420;
        case NDIlib_FourCC_video_type_YV12: return PixelFormat::YV12;
        case NDIlib_FourCC_video_type_BGRA: return PixelFormat::BGRA;
        case NDIlib_FourCC_video_type_BGRX: return PixelFormat::BGRX;
        case NDIlib_FourCC_video_type_RGBA: return PixelFormat::RGBA;
        case NDIlib_FourCC_video_type_RGBX: return PixelFormat::RGBX;
        case kFourCcNA48: return PixelFormat::NA48;
        case kFourCcNB48: return PixelFormat::NB48;
        case kFourCcNA4G: return PixelFormat::NA4G;
        case kFourCcNB4G: return PixelFormat::NB4G;
        default: return std::nullopt;
    }
}

std::optional<FieldMode> toFieldMode(NDIlib_frame_format_type_e type) {
    switch (type) {
        case NDIlib_frame_format_type_progressive: return FieldMode::Progressive;
        case NDIlib_frame_format_type_interleaved: return FieldMode::Interleaved;
        case NDIlib_frame_format_type_field_0: return FieldMode::Field0;
        case NDIlib_frame_format_type_field_1: return FieldMode::Field1;
        default: return std::nullopt;
    }
}

/// Whether a browser is what opens this address. Senders must not be able to have anything else started.
bool isWebAddress(std::string_view url) {
    constexpr std::size_t kLongest = 2000;  // More than that is good for nothing, and Android cannot pass on just any length.
    const std::size_t end = url.find("://");
    if (end == std::string_view::npos || url.size() > kLongest) return false;
    std::string scheme(url.substr(0, end));
    for (char& c : scheme) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return scheme == "http" || scheme == "https";
}

void sendMetadata(const ReceiverHandle& handle, std::string xml) {
    NDIlib_metadata_frame_t frame;
    frame.length = static_cast<int>(xml.size() + 1);
    frame.p_data = xml.data();
    handle.api().recv_send_metadata(handle.get(), &frame);
}

}  // namespace

ReceiverHandle::ReceiverHandle(std::shared_ptr<NdiRuntime> runtime, NDIlib_recv_instance_t instance)
    : runtime_(std::move(runtime)), instance_(instance) {}

ReceiverHandle::~ReceiverHandle() { runtime_->api().recv_destroy(instance_); }

std::unique_ptr<NdiReceiver> NdiReceiver::create(std::shared_ptr<NdiRuntime> runtime, const Options& options,
                                                 StreamListener& listener) {
    NDIlib_recv_create_v3_t settings;
    settings.source_to_connect_to.p_ndi_name = options.source.name.c_str();
    settings.source_to_connect_to.p_url_address = options.source.url.empty() ? nullptr : options.source.url.c_str();
    // Older runtimes do not know the 4:4:4 variant, which otherwise delivers just what `best` does.
    if (options.precision == Precision::Fastest) settings.color_format = NDIlib_recv_color_format_fastest;
    else if (runtime->isAtLeast(kNdi64)) settings.color_format = kColorFormatBest444;
    else settings.color_format = NDIlib_recv_color_format_best;
    switch (options.bandwidth) {
        case Bandwidth::Full: settings.bandwidth = NDIlib_recv_bandwidth_highest; break;
        case Bandwidth::Preview: settings.bandwidth = NDIlib_recv_bandwidth_lowest; break;
        case Bandwidth::AudioOnly: settings.bandwidth = NDIlib_recv_bandwidth_audio_only; break;
    }
    // Take fields as they come: the renderer de-interlaces them better, and without waiting for the second one.
    settings.allow_video_fields = true;
    settings.p_ndi_recv_name = options.receiverName.c_str();

    NDIlib_recv_instance_t instance = runtime->api().recv_create_v3(&settings);
    if (!instance) {
        LP_LOGE(kTag, "The NDI runtime could not create a receiver");
        return nullptr;
    }
    auto handle = std::make_shared<ReceiverHandle>(runtime, instance);
    return std::unique_ptr<NdiReceiver>(new NdiReceiver(std::move(runtime), std::move(handle), options, listener));
}

NdiReceiver::NdiReceiver(std::shared_ptr<NdiRuntime> runtime, std::shared_ptr<ReceiverHandle> handle,
                         const Options& options, StreamListener& listener)
    : runtime_(std::move(runtime)), handle_(std::move(handle)), listener_(listener) {
    const NdiApi& api = runtime_->api();

    if (api.recv_add_connection_metadata) {
        std::string product = "<ndi_product long_name=\"" + escapeXml(options.receiverName) +
                              "\" short_name=\"LumaPort\" manufacturer=\"LumaPort\" version=\"" +
                              escapeXml(options.productVersion) + "\"/>";
        NDIlib_metadata_frame_t frame;
        frame.length = static_cast<int>(product.size() + 1);
        frame.p_data = product.data();
        api.recv_add_connection_metadata(handle_->get(), &frame);
    }
    // Ask for the hardware decoder for H.264/HEVC sources. Sources using NDI's own codec ignore this.
    sendMetadata(*handle_, "<ndi_video_codec type=\"hardware\"/>");

    if (options.bandwidth != Bandwidth::AudioOnly) {
        videoWorker_.start("lp-video", ThreadRole::Display, [this] { runVideo(); });
    }
    if (options.audio) {
        audioWorker_.start("lp-audio", ThreadRole::Audio, [this] { runAudio(); });
    }
    metadataWorker_.start("lp-meta", ThreadRole::Normal, [this] { runMetadata(); });

    // Last, because looking up a server's name can take a while, and the picture should not wait for that.
    // Advertising is only possible through a discovery server, and creating an advertiser without one blocks.
    // Before 6.4, destroying one can bring down the whole process ("fixed a crash that could occur when
    // destroying NDI sender or receiver advertisers and listeners", its release notes say). Being listed in a
    // monitoring tool is not worth that.
    const std::string servers = normalizeHostList(options.discoveryServers);
    if (!servers.empty() && runtime_->isAtLeast(kNdi64) && api.recv_advertiser_create && api.recv_advertiser_destroy &&
        api.recv_advertiser_add_receiver && api.recv_advertiser_del_receiver) {
        NDIlib_recv_advertiser_create_t advertiser;
        advertiser.p_url_address = servers.c_str();
        advertiser_ = api.recv_advertiser_create(&advertiser);
        if (advertiser_) {
            api.recv_advertiser_add_receiver(advertiser_, handle_->get(), /*allow_controlling=*/false,
                                             /*allow_monitoring=*/true, nullptr);
        }
    }
}

NdiReceiver::~NdiReceiver() {
    // Signal all three first so they finish their final waits at the same time.
    videoWorker_.requestStop();
    audioWorker_.requestStop();
    metadataWorker_.requestStop();
    videoWorker_.stop();
    audioWorker_.stop();
    metadataWorker_.stop();
    if (advertiser_) {
        runtime_->api().recv_advertiser_del_receiver(advertiser_, handle_->get());
        runtime_->api().recv_advertiser_destroy(advertiser_);
    }
}

void NdiReceiver::handleOtherFrameType(NDIlib_frame_type_e type, Worker& worker) {
    switch (type) {
        case NDIlib_frame_type_status_change:
        case NDIlib_frame_type_source_change:
            capabilitiesDirty_.store(true, std::memory_order_release);
            break;
        case NDIlib_frame_type_error:
            // Returned immediately while the connection is broken: do not spin on it.
            worker.sleepFor(std::chrono::milliseconds(20));
            break;
        default:
            break;
    }
}

void NdiReceiver::runVideo() {
    const NdiApi& api = runtime_->api();
    while (!videoWorker_.stopping()) {
        NDIlib_video_frame_v2_t raw;
        const auto type = api.recv_capture_v3(handle_->get(), &raw, nullptr, nullptr, kCaptureTimeoutMs);
        if (type != NDIlib_frame_type_video) {
            handleOtherFrameType(type, videoWorker_);
            continue;
        }
        if (auto frame = wrap(raw, nowNs())) listener_.onVideoFrame(std::move(*frame));
    }
}

std::optional<VideoFrame> NdiReceiver::wrap(const NDIlib_video_frame_v2_t& raw, int64_t arrivalNs) {
    // From here on the frame is returned to the runtime on every path, including early exits.
    auto storage = std::make_unique<NdiFrameStorage>(handle_, raw);

    const auto pixel = toPixelFormat(raw.FourCC);
    const auto field = toFieldMode(raw.frame_format_type);
    VideoFrame frame;
    if (pixel && field && raw.p_data) {
        // The headers allow a stride of 0 for lines without padding.
        const int stride = raw.line_stride_in_bytes ? raw.line_stride_in_bytes : tightStride(*pixel, raw.xres);
        frame.format = {*pixel, raw.xres, raw.yres, stride, *field};
        if (auto planes = describePlanes(frame.format)) {
            frame.planes = *planes;
            frame.color = resolveColor(raw.p_metadata, arrivalNs, frame.colorFromMetadata);
            frame.rate = {raw.frame_rate_N, raw.frame_rate_D};
            // Not a number is never equal to itself, so the format would seem to change with every frame.
            frame.pictureAspect = std::isfinite(raw.picture_aspect_ratio) ? raw.picture_aspect_ratio : 0;
            frame.timecode100ns = raw.timecode;
            frame.timestamp100ns = raw.timestamp;
            frame.arrivalNs = arrivalNs;
            frame.sequence = nextSequence_++;
            frame.data = raw.p_data;
            frame.storage = std::move(storage);
            return frame;
        }
    }
    if (rejectedFrames_.fetch_add(1, std::memory_order_relaxed) == 0) {
        LP_LOGW(kTag, "Ignoring frames this receiver cannot interpret: %dx%d stride %d FourCC 0x%08x type %d", raw.xres,
                raw.yres, raw.line_stride_in_bytes, static_cast<unsigned>(raw.FourCC),
                static_cast<int>(raw.frame_format_type));
    }
    return std::nullopt;
}

ColorDescription NdiReceiver::resolveColor(const char* metadata, int64_t arrivalNs, bool& fromMetadata) {
    if (metadata && *metadata) {
        // Senders repeat the same string on every frame, so parse only when it changes.
        if (lastColorXml_ != metadata) {
            lastColorXml_ = metadata;
            const auto parsed = parseColorInfo(lastColorXml_);
            if (parsed) lastColor_ = parsed;
            else lastColorXml_.clear();
        }
        if (!lastColorXml_.empty()) lastColorNs_ = arrivalNs;
    }
    if (lastColor_ && arrivalNs - lastColorNs_ <= kColorInfoLifetimeNs) {
        fromMetadata = true;
        return *lastColor_;
    }
    lastColor_.reset();
    lastColorXml_.clear();
    fromMetadata = false;
    return {};
}

void NdiReceiver::runAudio() {
    const NdiApi& api = runtime_->api();
    while (!audioWorker_.stopping()) {
        NDIlib_audio_frame_v3_t raw;
        const auto type = api.recv_capture_v3(handle_->get(), nullptr, &raw, nullptr, kCaptureTimeoutMs);
        if (type != NDIlib_frame_type_audio) {
            handleOtherFrameType(type, audioWorker_);
            continue;
        }
        const bool plausible = raw.FourCC == NDIlib_FourCC_audio_type_FLTP && raw.p_data && raw.sample_rate >= 8000 &&
                               raw.sample_rate <= 384000 && raw.no_channels > 0 && raw.no_channels <= 256 &&
                               raw.no_samples > 0 && raw.no_samples <= 1 << 20;
        if (plausible) {
            const int tight = raw.no_samples * static_cast<int>(sizeof(float));
            AudioBlock block;
            block.sampleRate = raw.sample_rate;
            block.channels = raw.no_channels;
            block.samples = raw.no_samples;
            block.data = raw.p_data;
            block.channelStrideBytes = raw.channel_stride_in_bytes ? raw.channel_stride_in_bytes : tight;
            block.timecode100ns = raw.timecode;
            block.timestamp100ns = raw.timestamp;
            block.arrivalNs = nowNs();
            if (block.channelStrideBytes >= tight) listener_.onAudioBlock(block);
        }
        api.recv_free_audio_v3(handle_->get(), &raw);
    }
}

void NdiReceiver::runMetadata() {
    const NdiApi& api = runtime_->api();
    while (!metadataWorker_.stopping()) {
        if (capabilitiesDirty_.exchange(false, std::memory_order_acq_rel)) {
            const bool ptz = api.recv_ptz_is_supported && api.recv_ptz_is_supported(handle_->get());
            std::string url;
            if (api.recv_get_web_control) {
                if (const char* text = api.recv_get_web_control(handle_->get())) {
                    if (isWebAddress(text)) url = text;
                    api.recv_free_string(handle_->get(), text);
                }
            }
            std::lock_guard lock(healthMutex_);
            ptzSupported_ = ptz;
            webControlUrl_ = std::move(url);
        }

        NDIlib_metadata_frame_t raw;
        const auto type = api.recv_capture_v3(handle_->get(), nullptr, nullptr, &raw, kCaptureTimeoutMs);
        if (type != NDIlib_frame_type_metadata) {
            handleOtherFrameType(type, metadataWorker_);
            continue;
        }
        if (raw.p_data) {
            // `length` includes the terminator, but not every sender fills it in, or fills it in truthfully.
            const std::size_t limit = raw.length > 0 ? static_cast<std::size_t>(raw.length) : std::strlen(raw.p_data);
            listener_.onMetadata(std::string_view(raw.p_data, strnlen(raw.p_data, limit)));
        }
        api.recv_free_metadata(handle_->get(), &raw);
    }
}

StreamHealth NdiReceiver::health() {
    const NdiApi& api = runtime_->api();
    StreamHealth h;
    h.connected = api.recv_get_no_connections(handle_->get()) > 0;
    NDIlib_recv_performance_t total{}, dropped{};
    api.recv_get_performance(handle_->get(), &total, &dropped);
    h.videoFrames = total.video_frames;
    h.videoDropped = dropped.video_frames;
    h.audioFrames = total.audio_frames;
    h.audioDropped = dropped.audio_frames;
    NDIlib_recv_queue_t queue{};
    api.recv_get_queue(handle_->get(), &queue);
    h.videoQueue = queue.video_frames;
    h.rejectedFrames = rejectedFrames_.load(std::memory_order_relaxed);
    std::lock_guard lock(healthMutex_);
    h.ptzSupported = ptzSupported_;
    h.webControlUrl = webControlUrl_;
    return h;
}

bool NdiReceiver::setTally(bool onProgram, bool onPreview) {
    NDIlib_tally_t tally;
    tally.on_program = onProgram;
    tally.on_preview = onPreview;
    return runtime_->api().recv_set_tally(handle_->get(), &tally);
}

bool NdiReceiver::sendPtz(const PtzCommand& c) {
    const NdiApi& api = runtime_->api();
    const NDIlib_recv_instance_t r = handle_->get();
    const float x = std::clamp(c.x, -1.0f, 1.0f);
    const float y = std::clamp(c.y, -1.0f, 1.0f);
    const int preset = std::clamp(c.preset, 0, 99);
    switch (c.kind) {
        case PtzCommand::Kind::PanTiltSpeed: return api.recv_ptz_pan_tilt_speed && api.recv_ptz_pan_tilt_speed(r, x, y);
        case PtzCommand::Kind::ZoomSpeed: return api.recv_ptz_zoom_speed && api.recv_ptz_zoom_speed(r, x);
        case PtzCommand::Kind::FocusSpeed: return api.recv_ptz_focus_speed && api.recv_ptz_focus_speed(r, x);
        case PtzCommand::Kind::AutoFocus: return api.recv_ptz_auto_focus && api.recv_ptz_auto_focus(r);
        case PtzCommand::Kind::StorePreset: return api.recv_ptz_store_preset && api.recv_ptz_store_preset(r, preset);
        case PtzCommand::Kind::RecallPreset:
            return api.recv_ptz_recall_preset && api.recv_ptz_recall_preset(r, preset, std::max(0.0f, x));
        case PtzCommand::Kind::AutoWhiteBalance:
            return api.recv_ptz_white_balance_auto && api.recv_ptz_white_balance_auto(r);
        case PtzCommand::Kind::AutoExposure: return api.recv_ptz_exposure_auto && api.recv_ptz_exposure_auto(r);
    }
    return false;
}

}  // namespace lp

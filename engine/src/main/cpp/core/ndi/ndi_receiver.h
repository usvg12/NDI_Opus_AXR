#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "core/base/worker.h"
#include "core/ndi/finder.h"
#include "core/ndi/ndi_runtime.h"
#include "core/video/stream_source.h"

namespace lp {

/// Owns one NDI receiver. Video frames hold a reference to it, so it is destroyed only after the last of its
/// frames has been given back, whatever order the rest of the engine shuts down in.
class ReceiverHandle {
public:
    ReceiverHandle(std::shared_ptr<NdiRuntime> runtime, NDIlib_recv_instance_t instance);
    ~ReceiverHandle();
    ReceiverHandle(const ReceiverHandle&) = delete;
    ReceiverHandle& operator=(const ReceiverHandle&) = delete;

    const NdiApi& api() const { return runtime_->api(); }
    NDIlib_recv_instance_t get() const { return instance_; }

private:
    const std::shared_ptr<NdiRuntime> runtime_;
    const NDIlib_recv_instance_t instance_;
};

class NdiReceiver final : public StreamSource {
public:
    enum class Precision {
        Best,     ///< 16 bits where the source allows it, needed for HDR; and 4:4:4 if that is what it sends.
        Fastest,  ///< 8-bit 4:2:2: half the memory traffic.
    };
    enum class Bandwidth { Full, Preview, AudioOnly };

    struct Options {
        NdiSource source;
        Precision precision = Precision::Best;
        Bandwidth bandwidth = Bandwidth::Full;
        bool audio = true;
        std::string receiverName = "LumaPort";
        std::string productVersion = "1.0";
        std::string discoveryServers;  ///< When set, the receiver is advertised there for monitoring if that is safe.
    };

    /// Returns null if the runtime refuses to create a receiver. `listener` must outlive the result.
    static std::unique_ptr<NdiReceiver> create(std::shared_ptr<NdiRuntime> runtime, const Options& options,
                                               StreamListener& listener);
    ~NdiReceiver() override;

    StreamHealth health() override;
    bool setTally(bool onProgram, bool onPreview) override;
    bool sendPtz(const PtzCommand& command) override;

private:
    NdiReceiver(std::shared_ptr<NdiRuntime> runtime, std::shared_ptr<ReceiverHandle> handle, const Options& options,
                StreamListener& listener);

    void runVideo();
    void runAudio();
    void runMetadata();
    /// Handles the frame types any capture call may return besides the one it asked for.
    void handleOtherFrameType(NDIlib_frame_type_e type, Worker& worker);
    std::optional<VideoFrame> wrap(const NDIlib_video_frame_v2_t& raw, int64_t arrivalNs);
    ColorDescription resolveColor(const char* metadata, int64_t arrivalNs, bool& fromMetadata);

    const std::shared_ptr<NdiRuntime> runtime_;
    const std::shared_ptr<ReceiverHandle> handle_;
    StreamListener& listener_;
    NDIlib_recv_advertiser_instance_t advertiser_ = nullptr;

    std::atomic<bool> capabilitiesDirty_{true};
    std::atomic<int64_t> rejectedFrames_{0};
    uint64_t nextSequence_ = 0;

    // Colour metadata seen by the video thread.
    std::string lastColorXml_;
    std::optional<ColorDescription> lastColor_;
    int64_t lastColorNs_ = 0;

    // Guarded by healthMutex_.
    std::mutex healthMutex_;
    bool ptzSupported_ = false;
    std::string webControlUrl_;

    Worker videoWorker_;
    Worker audioWorker_;
    Worker metadataWorker_;
};

}  // namespace lp

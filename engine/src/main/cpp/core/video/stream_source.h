#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "core/video/video_frame.h"

namespace lp {

/// Planar float audio, valid only for the duration of the callback.
struct AudioBlock {
    int sampleRate = 0;
    int channels = 0;
    int samples = 0;  ///< Per channel.
    const uint8_t* data = nullptr;
    int channelStrideBytes = 0;
    int64_t timecode100ns = kTimestampUndefined;
    int64_t timestamp100ns = kTimestampUndefined;
    int64_t arrivalNs = 0;

    const float* channel(int index) const {
        return reinterpret_cast<const float*>(data + static_cast<std::ptrdiff_t>(index) * channelStrideBytes);
    }
};

/// Receives a stream. Each method is called from its own thread, so they may overlap one another.
class StreamListener {
public:
    virtual ~StreamListener() = default;
    virtual void onVideoFrame(VideoFrame frame) = 0;
    virtual void onAudioBlock(const AudioBlock& block) = 0;
    virtual void onMetadata(std::string_view xml) = 0;
};

struct StreamHealth {
    bool connected = false;
    int64_t videoFrames = 0;         ///< Received by the runtime, including ones it dropped.
    int64_t videoDropped = 0;        ///< Dropped by the runtime because we or the network were too slow.
    int64_t audioFrames = 0;
    int64_t audioDropped = 0;
    int videoQueue = 0;              ///< Frames decoded but not yet collected.
    int64_t rejectedFrames = 0;      ///< Frames whose description made no sense.
    bool ptzSupported = false;
    std::string webControlUrl;
};

struct PtzCommand {
    enum class Kind {
        PanTiltSpeed,  ///< x: +1 = left, y: +1 = up (NDI's convention).
        ZoomSpeed,     ///< x: +1 = in.
        FocusSpeed,    ///< x: +1 = nearer.
        AutoFocus,
        StorePreset,
        RecallPreset,  ///< x: speed, 0..1.
        AutoWhiteBalance,
        AutoExposure,
    };
    Kind kind = Kind::PanTiltSpeed;
    float x = 0;
    float y = 0;
    int preset = 0;

    /// It lasts until the next one of its kind.
    bool isSpeed() const { return kind == Kind::PanTiltSpeed || kind == Kind::ZoomSpeed || kind == Kind::FocusSpeed; }
};

/// Something that produces a stream: an NDI receiver, or the built-in test generator. Destroying it stops all
/// callbacks before the destructor returns.
class StreamSource {
public:
    virtual ~StreamSource() = default;
    virtual StreamHealth health() = 0;
    virtual bool setTally(bool onProgram, bool onPreview) = 0;
    virtual bool sendPtz(const PtzCommand& command) = 0;
};

}  // namespace lp

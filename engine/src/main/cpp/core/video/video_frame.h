#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/video/color.h"

namespace lp {

enum class PixelFormat : uint8_t {
    UYVY, UYVA, P216, PA16, NV12, I420, YV12, BGRA, BGRX, RGBA, RGBX,
    NA48, NB48, NA4G, NB4G,  ///< 4:4:4 in separate planes: 8 bits, 8 with alpha, 16, 16 with alpha.
};

/// How the lines of a frame relate to the picture.
enum class FieldMode : uint8_t {
    Progressive,
    Interleaved,  ///< Both fields woven into one full-height frame.
    Field0,       ///< Only the even lines (0, 2, 4...) of the picture; the frame is half height.
    Field1,       ///< Only the odd lines.
};

/// Texel layouts a plane can be uploaded as.
enum class PlaneTexel : uint8_t { R8, RG8, RGBA8, R16, RG16 };

int bytesPerTexel(PlaneTexel texel);

struct PlaneLayout {
    PlaneTexel texel = PlaneTexel::R8;
    std::size_t offset = 0;       ///< From the start of the frame data.
    std::size_t strideBytes = 0;
    int width = 0;                ///< In texels.
    int height = 0;
    std::size_t sizeBytes() const {
        // The last line need not be padded out to the stride.
        return height > 0 ? strideBytes * static_cast<std::size_t>(height - 1) +
                                static_cast<std::size_t>(width) * static_cast<std::size_t>(bytesPerTexel(texel))
                          : 0;
    }
    bool operator==(const PlaneLayout&) const = default;
};

struct FramePlanes {
    static constexpr int kMax = 4;
    std::array<PlaneLayout, kMax> plane;
    int count = 0;
    bool operator==(const FramePlanes&) const = default;
};

struct VideoFormat {
    PixelFormat pixel = PixelFormat::UYVY;
    int width = 0;
    int height = 0;  ///< Lines actually delivered: half the picture height for Field0/Field1.
    int strideBytes = 0;
    FieldMode field = FieldMode::Progressive;

    bool isField() const { return field == FieldMode::Field0 || field == FieldMode::Field1; }
    int pictureHeight() const { return isField() ? height * 2 : height; }
    bool hasAlpha() const;
    bool isRgb() const;
    int bitDepth() const;
    bool operator==(const VideoFormat&) const = default;
};

const char* toString(PixelFormat format);

/// "4:2:2" and the like, or "RGB": how much colour detail the format carries.
const char* samplingOf(PixelFormat format);

/// The largest width or height accepted from the network. Well above anything NDI carries, and low enough that
/// no size computation can overflow.
inline constexpr int kMaxFrameDimension = 16384;

/// Bytes from one line to the next if there is no padding, or 0 for a nonsensical width. This is how the NDI headers
/// define it. Where pairs of pixels share their chroma, that leaves no room for the last pair of an odd width.
int tightStride(PixelFormat format, int width);

/// Works out where each plane is, or returns nullopt if the description is not self-consistent. Frames that
/// fail this are never touched.
std::optional<FramePlanes> describePlanes(const VideoFormat& format);

struct FrameRate {
    int num = 0;
    int den = 1;
    double hz() const { return num > 0 && den > 0 ? static_cast<double>(num) / den : 0; }
    bool operator==(const FrameRate&) const = default;
};

/// Owns whatever memory a frame points into, returning it (to the NDI runtime or a pool) when destroyed.
class FrameStorage {
public:
    virtual ~FrameStorage() = default;
};

inline constexpr int64_t kTimestampUndefined = INT64_MAX;

/// A received picture. Move-only; the pixels are released when it is destroyed, on whichever thread that is.
struct VideoFrame {
    VideoFormat format;
    FramePlanes planes;
    ColorDescription color;
    bool colorFromMetadata = false;
    FrameRate rate;                               ///< Declared by the sender, and corrected if that is wrong.
    bool steady = true;                           ///< False if the source does not keep to any rate.
    float pictureAspect = 0;                      ///< Width / height; 0 means square pixels.
    int64_t timecode100ns = kTimestampUndefined;
    int64_t timestamp100ns = kTimestampUndefined;  ///< When the sender submitted it (sender's UTC clock).
    int64_t arrivalNs = 0;                         ///< When it left the NDI runtime (our monotonic clock).
    uint64_t sequence = 0;                         ///< Counts frames received on this connection.
    const uint8_t* data = nullptr;
    std::unique_ptr<FrameStorage> storage;

    VideoFrame() = default;
    VideoFrame(VideoFrame&&) noexcept = default;
    VideoFrame& operator=(VideoFrame&&) noexcept = default;
    VideoFrame(const VideoFrame&) = delete;
    VideoFrame& operator=(const VideoFrame&) = delete;

    /// Nominal time between consecutive frames (or fields) in nanoseconds, or 0 if unknown.
    int64_t intervalNs() const;
};

}  // namespace lp

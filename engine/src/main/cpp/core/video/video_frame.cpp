#include "core/video/video_frame.h"

namespace lp {

int bytesPerTexel(PlaneTexel texel) {
    switch (texel) {
        case PlaneTexel::R8: return 1;
        case PlaneTexel::RG8: return 2;
        case PlaneTexel::R16: return 2;
        case PlaneTexel::RGBA8: return 4;
        case PlaneTexel::RG16: return 4;
    }
    return 1;
}

bool VideoFormat::hasAlpha() const {
    switch (pixel) {
        case PixelFormat::UYVA:
        case PixelFormat::PA16:
        case PixelFormat::BGRA:
        case PixelFormat::RGBA:
        case PixelFormat::NB48:
        case PixelFormat::NB4G: return true;
        default: return false;
    }
}

bool VideoFormat::isRgb() const {
    return pixel == PixelFormat::BGRA || pixel == PixelFormat::BGRX || pixel == PixelFormat::RGBA ||
           pixel == PixelFormat::RGBX;
}

int VideoFormat::bitDepth() const {
    switch (pixel) {
        case PixelFormat::P216:
        case PixelFormat::PA16:
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: return 16;
        default: return 8;
    }
}

const char* toString(PixelFormat format) {
    switch (format) {
        case PixelFormat::UYVY: return "UYVY";
        case PixelFormat::UYVA: return "UYVA";
        case PixelFormat::P216: return "P216";
        case PixelFormat::PA16: return "PA16";
        case PixelFormat::NV12: return "NV12";
        case PixelFormat::I420: return "I420";
        case PixelFormat::YV12: return "YV12";
        case PixelFormat::BGRA: return "BGRA";
        case PixelFormat::BGRX: return "BGRX";
        case PixelFormat::RGBA: return "RGBA";
        case PixelFormat::RGBX: return "RGBX";
        case PixelFormat::NA48: return "NA48";
        case PixelFormat::NB48: return "NB48";
        case PixelFormat::NA4G: return "NA4G";
        case PixelFormat::NB4G: return "NB4G";
    }
    return "?";
}

const char* samplingOf(PixelFormat format) {
    switch (format) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA:
        case PixelFormat::P216:
        case PixelFormat::PA16: return "4:2:2";
        case PixelFormat::NV12:
        case PixelFormat::I420:
        case PixelFormat::YV12: return "4:2:0";
        case PixelFormat::NA48:
        case PixelFormat::NB48:
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: return "4:4:4";
        case PixelFormat::BGRA:
        case PixelFormat::BGRX:
        case PixelFormat::RGBA:
        case PixelFormat::RGBX: return "RGB";
    }
    return "?";
}

int tightStride(PixelFormat format, int width) {
    if (width <= 0 || width > kMaxFrameDimension) return 0;
    const int even = (width + 1) / 2 * 2;  // Chroma is shared by pairs of pixels.
    switch (format) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA:
        case PixelFormat::P216:
        case PixelFormat::PA16: return even * 2;
        case PixelFormat::NV12:
        case PixelFormat::I420:
        case PixelFormat::YV12: return even;
        case PixelFormat::NA48:
        case PixelFormat::NB48: return width;
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: return width * 2;
        case PixelFormat::BGRA:
        case PixelFormat::BGRX:
        case PixelFormat::RGBA:
        case PixelFormat::RGBX: return width * 4;
    }
    return 0;
}

std::optional<FramePlanes> describePlanes(const VideoFormat& f) {
    if (f.width <= 0 || f.height <= 0 || f.width > kMaxFrameDimension || f.height > kMaxFrameDimension) {
        return std::nullopt;
    }
    if (f.strideBytes <= 0 || f.strideBytes > kMaxFrameDimension * 8) return std::nullopt;

    const auto stride = static_cast<std::size_t>(f.strideBytes);
    const auto lines = static_cast<std::size_t>(f.height);
    const int chromaWidth = (f.width + 1) / 2;
    const int chromaHeight = (f.height + 1) / 2;

    FramePlanes p;
    const auto add = [&](PlaneTexel texel, std::size_t offset, std::size_t planeStride, int width, int height) {
        p.plane[static_cast<std::size_t>(p.count++)] = {texel, offset, planeStride, width, height};
    };
    switch (f.pixel) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA:
            add(PlaneTexel::RGBA8, 0, stride, chromaWidth, f.height);
            if (f.pixel == PixelFormat::UYVA) add(PlaneTexel::R8, stride * lines, stride / 2, f.width, f.height);
            break;
        case PixelFormat::P216:
        case PixelFormat::PA16:
            add(PlaneTexel::R16, 0, stride, f.width, f.height);
            add(PlaneTexel::RG16, stride * lines, stride, chromaWidth, f.height);
            if (f.pixel == PixelFormat::PA16) add(PlaneTexel::R16, stride * lines * 2, stride, f.width, f.height);
            break;
        case PixelFormat::NV12:
            add(PlaneTexel::R8, 0, stride, f.width, f.height);
            add(PlaneTexel::RG8, stride * lines, stride, chromaWidth, chromaHeight);
            break;
        case PixelFormat::I420:
        case PixelFormat::YV12: {
            // Always listed as Y, Cb, Cr; YV12 merely stores Cr first.
            const std::size_t first = stride * lines;
            const std::size_t second = first + (stride / 2) * static_cast<std::size_t>(chromaHeight);
            const bool cbFirst = f.pixel == PixelFormat::I420;
            add(PlaneTexel::R8, 0, stride, f.width, f.height);
            add(PlaneTexel::R8, cbFirst ? first : second, stride / 2, chromaWidth, chromaHeight);
            add(PlaneTexel::R8, cbFirst ? second : first, stride / 2, chromaWidth, chromaHeight);
            break;
        }
        case PixelFormat::BGRA:
        case PixelFormat::BGRX:
        case PixelFormat::RGBA:
        case PixelFormat::RGBX:
            add(PlaneTexel::RGBA8, 0, stride, f.width, f.height);
            break;
        case PixelFormat::NA48:
        case PixelFormat::NB48:
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: {
            const PlaneTexel texel = f.bitDepth() == 16 ? PlaneTexel::R16 : PlaneTexel::R8;
            const std::size_t count = f.hasAlpha() ? 4 : 3;
            for (std::size_t i = 0; i < count; ++i) add(texel, stride * lines * i, stride, f.width, f.height);
            break;
        }
    }
    for (int i = 0; i < p.count; ++i) {
        const PlaneLayout& plane = p.plane[static_cast<std::size_t>(i)];
        const auto rowBytes =
            static_cast<std::size_t>(plane.width) * static_cast<std::size_t>(bytesPerTexel(plane.texel));
        if (plane.strideBytes < rowBytes) return std::nullopt;
    }
    return p;
}

int64_t VideoFrame::intervalNs() const {
    const double hz = rate.hz();
    if (hz < 1 || hz > 1000) return 0;
    // The frame rate counts whole pictures; fields arrive twice as often.
    return static_cast<int64_t>(1e9 / (format.isField() ? hz * 2 : hz));
}

}  // namespace lp

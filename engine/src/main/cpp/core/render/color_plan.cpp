#include "core/render/color_plan.h"

#include <algorithm>
#include <cmath>

#include "core/video/color_math.h"

namespace lp {
namespace {

void storeRow(float (&row)[4], const std::array<double, 3>& xyz, double w) {
    for (std::size_t i = 0; i < 3; ++i) row[i] = static_cast<float>(xyz[i]);
    row[3] = static_cast<float>(w);
}

UnpackLayout layoutOf(PixelFormat format) {
    switch (format) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA: return UnpackLayout::Packed422;
        case PixelFormat::P216:
        case PixelFormat::PA16: return UnpackLayout::SemiPlanar422;
        case PixelFormat::NV12: return UnpackLayout::SemiPlanar420;
        case PixelFormat::I420:
        case PixelFormat::YV12: return UnpackLayout::Planar420;
        case PixelFormat::NA48:
        case PixelFormat::NB48:
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: return UnpackLayout::Planar444;
        case PixelFormat::BGRA:
        case PixelFormat::BGRX:
        case PixelFormat::RGBA:
        case PixelFormat::RGBX: break;
    }
    return UnpackLayout::Rgba;
}

}  // namespace

const char* toString(SurfaceEncoding encoding) {
    switch (encoding) {
        case SurfaceEncoding::Srgb: return "sRGB";
        case SurfaceEncoding::DisplayP3: return "Display P3";
        case SurfaceEncoding::Hdr10: return "HDR10";
        case SurfaceEncoding::Hlg: return "HLG";
    }
    return "?";
}

ColorDescription effectiveColor(const ColorDescription& color, const PictureSettings& settings) {
    ColorDescription result = color;
    if (settings.matrix) result.matrix = *settings.matrix;
    return result;
}

ColorPlan planColor(const VideoFormat& format, const ColorDescription& described, const PictureSettings& s,
                    SurfaceEncoding surface, int surfaceBits) {
    ColorPlan plan;
    const ColorDescription color = effectiveColor(described, s);
    const int bits = format.bitDepth();
    plan.layout = layoutOf(format.pixel);
    plan.sixteenBit = bits > 8;
    const bool rgb = plan.layout == UnpackLayout::Rgba;
    if (format.hasAlpha() && s.useAlpha) plan.alpha = rgb ? UnpackAlpha::Texel : UnpackAlpha::Plane;
    plan.key = s.key;
    PassParams& p = plan.params;
    if (s.opaque) p.picture[3] |= kOnBlack;

    // Samples to RGB, with the viewer's adjustments folded into the same matrix so that they cost nothing and
    // lose no precision.
    const double contrast = std::clamp(static_cast<double>(s.contrast), 0.0, 4.0);
    const double brightness = std::clamp(static_cast<double>(s.brightness), -1.0, 1.0);
    const double saturation = std::clamp(static_cast<double>(s.saturation), 0.0, 4.0);
    const LumaWeights w = lumaWeights(color.matrix);
    const std::array<double, 3> luma = {w.kr, w.kg(), w.kb};
    if (rgb && (format.pixel == PixelFormat::BGRA || format.pixel == PixelFormat::BGRX)) p.picture[3] |= kSwapRedAndBlue;
    if (rgb && !plan.key) {
        for (std::size_t i = 0; i < 3; ++i) {
            std::array<double, 3> row{};
            for (std::size_t j = 0; j < 3; ++j) row[j] = contrast * ((1 - saturation) * luma[j] + (i == j ? saturation : 0));
            storeRow(p.toRgb[i], row, brightness);
        }
    } else {
        LimitedRange range = limitedRange(bits);
        if (s.fullRange) {
            range.black = 0;
            range.lumaScale = range.chromaScale = 1;
        }
        if (rgb) {  // Keying needs chroma, which the shader calculates: exactly, and centred at 0.
            range = {.black = 0, .lumaScale = 1, .neutral = 0, .chromaScale = 1};
            storeRow(p.luma, luma, 0);
        }
        const Mat3 m = yccToRgb(color.matrix);
        const double chromaGain = contrast * saturation * range.chromaScale;
        for (std::size_t i = 0; i < 3; ++i) {
            const auto& row = m.m[i];
            storeRow(p.toRgb[i], {row[0] * contrast * range.lumaScale, row[1] * chromaGain, row[2] * chromaGain},
                     row[0] * (brightness - contrast * range.black * range.lumaScale) - (row[1] + row[2]) * chromaGain * range.neutral);
        }

        const Vec3 key = rgbToYcc(color.matrix) *
                         Vec3{static_cast<double>(s.keyColor[0]), static_cast<double>(s.keyColor[1]), static_cast<double>(s.keyColor[2])};
        const double length = std::max(std::hypot(key[1], key[2]), 1e-6);
        const double unit = 1 / range.chromaScale;  // From normalised chroma to samples.
        const double inner = std::max(0.0, static_cast<double>(s.keySimilarity));
        const double outer = inner + std::max(1e-3, static_cast<double>(s.keySmoothness));
        p.key[0] = static_cast<float>(key[1] * unit);
        p.key[1] = static_cast<float>(key[2] * unit);
        p.key[2] = static_cast<float>(inner * unit);
        p.key[3] = static_cast<float>(outer * unit);
        p.despill[0] = static_cast<float>(key[1] / length);
        p.despill[1] = static_cast<float>(key[2] / length);
        p.despill[2] = std::clamp(s.keySpill, 0.0f, 1.0f);
        p.despill[3] = static_cast<float>(range.neutral);
    }

    // From the source's transfer function and primaries to the surface's.
    const Mat3 toSurface = surface == SurfaceEncoding::DisplayP3
                               ? (color.primaries == Primaries::Bt2020 ? bt2020ToDisplayP3() : bt709ToDisplayP3())
                               : primariesToPrimaries(color.primaries, Primaries::Bt709);
    const std::array<double, 3> luminance = surface == SurfaceEncoding::DisplayP3
                                                ? std::array<double, 3>{0.2290, 0.6917, 0.0793}
                                                : std::array<double, 3>{0.2126, 0.7152, 0.0722};
    for (std::size_t i = 0; i < 3; ++i) storeRow(p.gamut[i], toSurface.m[i], luminance[i]);

    const double sourcePeak = color.transfer == Transfer::Pq ? std::clamp(static_cast<double>(s.hdrPeakNits), 203.0, 10000.0) : 1000.0;
    p.tone[0] = static_cast<float>(sourcePeak);
    p.tone[1] = 203;    // BT.2408 diffuse white is the brightest thing an SDR surface can show.
    p.tone[2] = 1.2f;   // The HLG system gamma for a 1000 nit display.
    p.tone[3] = s.gamma;
    if (color.isHdr()) {
        const bool hlg = color.transfer == Transfer::Hlg;
        if (!isHdr(surface)) plan.tone = hlg ? ToneMode::HlgToSdr : ToneMode::PqToSdr;
        else if (hlg && surface == SurfaceEncoding::Hdr10) plan.tone = ToneMode::HlgToPq;
    } else if (color.primaries == Primaries::Bt2020 || surface == SurfaceEncoding::DisplayP3) {
        plan.tone = ToneMode::Gamut;
    } else if (s.gamma > 1 && s.gamma < 4) {
        plan.tone = ToneMode::Gamma;
    }

    p.dither[0] = s.dither ? 1 : 0;
    p.dither[3] = static_cast<float>((1 << surfaceBits) - 1);
    return plan;
}

}  // namespace lp

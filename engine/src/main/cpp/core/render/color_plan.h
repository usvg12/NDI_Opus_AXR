#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "core/video/color.h"
#include "core/video/stereo_detector.h"
#include "core/video/video_frame.h"

namespace lp {

/// What the numbers written to a surface mean.
enum class SurfaceEncoding : uint8_t { Srgb = 0, DisplayP3 = 1, Hdr10 = 2, Hlg = 3 };
const char* toString(SurfaceEncoding encoding);
inline bool isHdr(SurfaceEncoding e) { return e == SurfaceEncoding::Hdr10 || e == SurfaceEncoding::Hlg; }

/// Everything about the picture that the viewer can change.
struct PictureSettings {
    std::optional<Matrix> matrix;  ///< Empty: whatever the source says, else Rec.709.
    bool fullRange = false;        ///< The source ignores convention and uses codes 0-255.
    float brightness = 0;          ///< -1..1, added to luma.
    float contrast = 1;
    float saturation = 1;
    float gamma = 0;               ///< Display gamma to emulate, for example 2.4. 0: leave as sRGB.
    float sharpness = 0.7f;        ///< Of the scaler, 0..1.
    float hdrPeakNits = 1000;      ///< Assumed brightest highlight in the source when tone mapping.

    bool useAlpha = true;
    bool key = false;
    std::array<float, 3> keyColor = {0, 1, 0};
    float keySimilarity = 0.18f;   ///< Chroma distance treated as background.
    float keySmoothness = 0.10f;   ///< Width of the soft edge beyond it.
    float keySpill = 0.8f;

    StereoLayout layout = StereoLayout::Mono;
    bool swapEyes = false;
    // For ordinary displays, which cannot tell the eyes apart and have nothing behind the picture.
    bool singleEye = false;  ///< Leave out the second eye.
    bool opaque = false;     ///< Show black where the picture is transparent.
    bool exactSize = false;  ///< Fill the pixels of the view one by one.
    bool deinterlace = true;
    bool dither = true;

    bool operator==(const PictureSettings&) const = default;
};

// Values of the specialisation constants in unpack.frag.
enum class UnpackLayout : int32_t {
    Packed422 = 0, SemiPlanar422 = 1, SemiPlanar420 = 2, Planar420 = 3, Rgba = 4, Planar444 = 5
};
enum class UnpackAlpha : int32_t { Opaque = 0, Plane = 1, Texel = 2 };
enum class ToneMode : int32_t { None = 0, Gamma = 1, Gamut = 2, HlgToPq = 3, PqToSdr = 4, HlgToSdr = 5 };

// Flags in PassParams::picture[3]; the same as in params.glsl.
constexpr int32_t kSwapRedAndBlue = 1;
constexpr int32_t kOnBlack = 2;

/// Matches `Params` in params.glsl.
struct PassParams {
    float toRgb[3][4] = {};
    float gamut[3][4] = {};
    float key[4] = {};
    float despill[4] = {};
    float tone[4] = {};
    float dither[4] = {};
    float luma[4] = {};
    int32_t picture[4] = {};
    int32_t field[4] = {};
};
static_assert(sizeof(PassParams) == 208);

/// How to turn one kind of source into one kind of output.
struct ColorPlan {
    UnpackLayout layout = UnpackLayout::Packed422;
    UnpackAlpha alpha = UnpackAlpha::Opaque;
    ToneMode tone = ToneMode::None;
    bool key = false;
    bool sixteenBit = false;
    PassParams params;

    bool hasAlpha() const { return alpha != UnpackAlpha::Opaque || key; }
};

ColorPlan planColor(const VideoFormat& format, const ColorDescription& color, const PictureSettings& settings,
                    SurfaceEncoding surface, int surfaceBits);

/// The source's own description with the viewer's override applied.
ColorDescription effectiveColor(const ColorDescription& color, const PictureSettings& settings);

}  // namespace lp

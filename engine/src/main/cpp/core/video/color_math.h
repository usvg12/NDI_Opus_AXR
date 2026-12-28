#pragma once

#include <array>

#include "core/video/color.h"

// Reference colour science in double precision. The renderer takes its constants from here, and the GPU tests
// compare the shaders' output against these same functions evaluated on the CPU.

namespace lp {

using Vec3 = std::array<double, 3>;

struct Mat3 {
    std::array<std::array<double, 3>, 3> m{};  // Row-major.

    static Mat3 identity();
    Vec3 operator*(const Vec3& v) const;
    Mat3 operator*(const Mat3& other) const;
    Mat3 inverse() const;
};

/// Luma weights of red and blue.
struct LumaWeights {
    double kr, kb;
    double kg() const { return 1 - kr - kb; }
};
LumaWeights lumaWeights(Matrix matrix);

/// Y in 0..1 and Cb, Cr in -0.5..0.5 to and from non-linear R'G'B' in 0..1.
Mat3 yccToRgb(Matrix matrix);
Mat3 rgbToYcc(Matrix matrix);

/// Limited ("video") range, relative to samples normalised the way the GPU reads them (code / maximum code).
struct LimitedRange {
    double black;         ///< Luma of black.
    double lumaScale;     ///< Multiplies (sample - black) to give 0..1.
    double neutral;       ///< Chroma of grey.
    double chromaScale;   ///< Multiplies (sample - neutral) to give -0.5..0.5.
};
LimitedRange limitedRange(int bitsPerSample);

/// Linear-light conversion between primaries (both D65).
Mat3 primariesToPrimaries(Primaries from, Primaries to);
Mat3 bt2020ToDisplayP3();
Mat3 bt709ToDisplayP3();

/// SMPTE ST 2084. Linear values are fractions of 10,000 cd/m2.
double pqEotf(double signal);
double pqInverseEotf(double linear);

/// BT.2100 HLG. Scene light in 0..1.
double hlgInverseOetf(double signal);
double hlgOetf(double scene);

double srgbEotf(double signal);
double srgbInverseEotf(double linear);

}  // namespace lp

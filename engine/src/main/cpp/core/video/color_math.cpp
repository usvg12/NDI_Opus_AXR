#include "core/video/color_math.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace lp {
namespace {

struct Chromaticities {
    double rx, ry, gx, gy, bx, by;
};
constexpr double kD65x = 0.3127, kD65y = 0.3290;
constexpr Chromaticities kBt709{0.640, 0.330, 0.300, 0.600, 0.150, 0.060};
constexpr Chromaticities kBt2020{0.708, 0.292, 0.170, 0.797, 0.131, 0.046};
constexpr Chromaticities kDisplayP3{0.680, 0.320, 0.265, 0.690, 0.150, 0.060};

Mat3 rgbToXyz(const Chromaticities& c) {
    const auto xyz = [](double x, double y) { return Vec3{x / y, 1.0, (1 - x - y) / y}; };
    const Vec3 r = xyz(c.rx, c.ry), g = xyz(c.gx, c.gy), b = xyz(c.bx, c.by), w = xyz(kD65x, kD65y);
    Mat3 p;
    for (std::size_t i = 0; i < 3; ++i) p.m[i] = {r[i], g[i], b[i]};
    const Vec3 s = p.inverse() * w;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) p.m[i][j] *= s[j];
    }
    return p;
}

Mat3 convert(const Chromaticities& from, const Chromaticities& to) { return rgbToXyz(to).inverse() * rgbToXyz(from); }

const Chromaticities& chromaticities(Primaries p) { return p == Primaries::Bt2020 ? kBt2020 : kBt709; }

}  // namespace

Mat3 Mat3::identity() {
    Mat3 r;
    for (std::size_t i = 0; i < 3; ++i) r.m[i][i] = 1;
    return r;
}

Vec3 Mat3::operator*(const Vec3& v) const {
    Vec3 r{};
    for (std::size_t i = 0; i < 3; ++i) r[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
    return r;
}

Mat3 Mat3::operator*(const Mat3& o) const {
    Mat3 r;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            for (std::size_t k = 0; k < 3; ++k) r.m[i][j] += m[i][k] * o.m[k][j];
        }
    }
    return r;
}

Mat3 Mat3::inverse() const {
    const auto& a = m;
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                       a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    Mat3 r;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            const std::size_t r0 = (j + 1) % 3, r1 = (j + 2) % 3, c0 = (i + 1) % 3, c1 = (i + 2) % 3;
            r.m[i][j] = (a[r0][c0] * a[r1][c1] - a[r0][c1] * a[r1][c0]) / det;
        }
    }
    return r;
}

LumaWeights lumaWeights(Matrix matrix) {
    switch (matrix) {
        case Matrix::Bt601: return {0.299, 0.114};
        case Matrix::Bt709: return {0.2126, 0.0722};
        case Matrix::Bt2020: return {0.2627, 0.0593};
    }
    return {0.2126, 0.0722};
}

Mat3 yccToRgb(Matrix matrix) {
    const LumaWeights w = lumaWeights(matrix);
    const double r = 2 * (1 - w.kr), b = 2 * (1 - w.kb);
    Mat3 out;
    out.m[0] = {1, 0, r};
    out.m[1] = {1, -b * w.kb / w.kg(), -r * w.kr / w.kg()};
    out.m[2] = {1, b, 0};
    return out;
}

Mat3 rgbToYcc(Matrix matrix) { return yccToRgb(matrix).inverse(); }

LimitedRange limitedRange(int bits) {
    const double unit = static_cast<double>(1 << (bits - 8));
    const double max = static_cast<double>((1 << bits) - 1);
    return {16 * unit / max, max / (219 * unit), 128 * unit / max, max / (224 * unit)};
}

Mat3 primariesToPrimaries(Primaries from, Primaries to) {
    return from == to ? Mat3::identity() : convert(chromaticities(from), chromaticities(to));
}

Mat3 bt2020ToDisplayP3() { return convert(kBt2020, kDisplayP3); }
Mat3 bt709ToDisplayP3() { return convert(kBt709, kDisplayP3); }

namespace {
constexpr double kPqM1 = 2610.0 / 16384, kPqM2 = 2523.0 / 4096 * 128;
constexpr double kPqC1 = 3424.0 / 4096, kPqC2 = 2413.0 / 4096 * 32, kPqC3 = 2392.0 / 4096 * 32;
constexpr double kHlgA = 0.17883277, kHlgB = 1 - 4 * kHlgA;
const double kHlgC = 0.5 - kHlgA * std::log(4 * kHlgA);
}  // namespace

double pqEotf(double signal) {
    const double e = std::pow(std::clamp(signal, 0.0, 1.0), 1 / kPqM2);
    return std::pow(std::max(e - kPqC1, 0.0) / (kPqC2 - kPqC3 * e), 1 / kPqM1);
}

double pqInverseEotf(double linear) {
    const double l = std::pow(std::clamp(linear, 0.0, 1.0), kPqM1);
    return std::pow((kPqC1 + kPqC2 * l) / (1 + kPqC3 * l), kPqM2);
}

double hlgInverseOetf(double signal) {
    const double e = std::clamp(signal, 0.0, 1.0);
    return e <= 0.5 ? e * e / 3 : (std::exp((e - kHlgC) / kHlgA) + kHlgB) / 12;
}

double hlgOetf(double scene) {
    const double s = std::clamp(scene, 0.0, 1.0);
    return s <= 1.0 / 12 ? std::sqrt(3 * s) : kHlgA * std::log(12 * s - kHlgB) + kHlgC;
}

double srgbEotf(double signal) {
    return signal <= 0.04045 ? signal / 12.92 : std::pow((signal + 0.055) / 1.055, 2.4);
}

double srgbInverseEotf(double linear) {
    return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
}

}  // namespace lp

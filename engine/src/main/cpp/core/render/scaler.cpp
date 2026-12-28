#include "core/render/scaler.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace lp {
namespace {

double sinc(double x) {
    if (std::fabs(x) < 1e-9) return 1;
    const double px = std::numbers::pi * x;
    return std::sin(px) / px;
}

double lanczos(double x, double radius) { return std::fabs(x) < radius ? sinc(x) * sinc(x / radius) : 0; }

double mitchell(double x) {
    constexpr double b = 1.0 / 3, c = 1.0 / 3;
    x = std::fabs(x);
    if (x < 1) return ((12 - 9 * b - 6 * c) * x * x * x + (-18 + 12 * b + 6 * c) * x * x + (6 - 2 * b)) / 6;
    if (x < 2) return ((-b - 6 * c) * x * x * x + (6 * b + 30 * c) * x * x + (-12 * b - 48 * c) * x + (8 * b + 24 * c)) / 6;
    return 0;
}

}  // namespace

AxisPlan planAxis(int inSize, int outSize, int eyes, float sharpness) {
    const int eyeIn = inSize / eyes, eyeOut = outSize / eyes;
    const double ratio = static_cast<double>(eyeIn) / eyeOut;
    // When shrinking, the kernel is stretched to cover every source texel; otherwise detail would alias.
    double stretch = std::max(1.0, ratio);
    const double sharp = std::clamp(static_cast<double>(sharpness), 0.0, 1.0);
    // Lanczos-3 stretched far would need a great many taps for a difference nobody could see.
    const double lobes = stretch <= 2 ? 3 : 2;
    const double radius = (sharp > 0 ? lobes : 2.0);

    AxisPlan plan;
    plan.outSize = outSize;
    int taps = static_cast<int>(std::ceil(2 * radius * stretch));
    taps = std::min((taps + 3) / 4 * 4, kMaxScalerTaps);
    plan.taps = taps;
    plan.texels.assign(static_cast<std::size_t>(plan.rows() * outSize * 4), 0.0f);
    // Beyond the tap limit (shrinking more than about 8 times) narrow the kernel so that it still fits.
    stretch = std::min(stretch, taps / (2 * radius));

    const auto texel = [&](int row, int column, int component) -> float& {
        return plan.texels[static_cast<std::size_t>((row * outSize + column) * 4 + component)];
    };
    std::vector<double> weights(static_cast<std::size_t>(taps));
    for (int i = 0; i < outSize; ++i) {
        const int eye = std::min(i / eyeOut, eyes - 1);
        const double centre = (i - eye * eyeOut + 0.5) * ratio - 0.5 + eye * eyeIn;
        const int first = static_cast<int>(std::floor(centre)) - taps / 2 + 1;
        double sum = 0;
        int nearestFirst = taps, nearestLast = -1;
        for (int t = 0; t < taps; ++t) {
            const double d = (first + t - centre) / stretch;
            const double w = sharp * lanczos(d, lobes) + (1 - sharp) * mitchell(d);
            weights[static_cast<std::size_t>(t)] = w;
            sum += w;
            if (std::fabs(d) < 1) {
                nearestFirst = std::min(nearestFirst, t);
                nearestLast = std::max(nearestLast, t);
            }
        }
        texel(0, i, 0) = static_cast<float>(first);
        texel(0, i, 1) = static_cast<float>(eye * eyeIn);
        texel(0, i, 2) = static_cast<float>((eye + 1) * eyeIn - 1);
        texel(0, i, 3) = static_cast<float>(nearestFirst << 8 | nearestLast);
        for (int t = 0; t < taps; ++t) {
            texel(1 + t / 4, i, t % 4) = static_cast<float>(weights[static_cast<std::size_t>(t)] / sum);
        }
    }
    return plan;
}

}  // namespace lp

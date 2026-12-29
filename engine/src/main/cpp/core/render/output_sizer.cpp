#include "core/render/output_sizer.h"

#include <algorithm>
#include <cmath>

namespace lp {
namespace {

constexpr double kDensity = 1.15;     // Pixels rendered per display pixel covered.
constexpr double kSteps = 8;          // Sizes are multiples of an eighth of the source's.
constexpr double kMaxEnlargement = 2;  // Beyond this there is no more detail to bring out.
constexpr double kMinimum = 0.125;

double scaleFor(int source, int view) {
    const double wanted = view * kDensity / source;
    const double stepped = std::ceil(std::clamp(wanted, kMinimum, kMaxEnlargement) * kSteps) / kSteps;
    // Resampling by a hair costs sharpness and buys nothing.
    return stepped >= 0.85 && wanted <= 1.2 ? 1.0 : stepped;
}

int toEven(double v) { return std::max(2, static_cast<int>(std::lround(v / 2)) * 2); }

}  // namespace

EyeSize OutputSizer::ideal(EyeSize source, EyeSize view, int columns, int rows, bool exact) const {
    double sx = 1, sy = 1;
    exact = exact && !view.empty();
    if (exact) {
        sx = static_cast<double>(view.width) / source.width;
        sy = static_cast<double>(view.height) / source.height;
    } else if (!view.empty()) {
        sx = scaleFor(source.width, view.width);
        sy = scaleFor(source.height, view.height);
        // Unless the picture is deliberately squeezed, both axes should agree.
        const double shape = (static_cast<double>(view.width) / source.width) / (static_cast<double>(view.height) / source.height);
        if (shape > 0.9 && shape < 1.1) sx = sy = std::max(sx, sy);
    }
    double width = source.width * sx, height = source.height * sy;
    double shrink = 1;
    shrink = std::min(shrink, limits_.maxWidth / (width * columns));
    shrink = std::min(shrink, limits_.maxHeight / (height * rows));
    shrink = std::min(shrink, std::sqrt(static_cast<double>(limits_.maxPixels) / (width * columns * height * rows)));
    if (shrink < 1) {
        width *= shrink;
        height *= shrink;
        return {std::max(2, static_cast<int>(width / 2) * 2), std::max(2, static_cast<int>(height / 2) * 2)};
    }
    if (exact) return view;
    // At 1:1 keep the size exactly, or the scaler would run for nothing.
    return {sx == 1 ? source.width : toEven(width), sy == 1 ? source.height : toEven(height)};
}

bool OutputSizer::stillGood(EyeSize view) const {
    if (view.empty() || current_.empty()) return false;
    const auto good = [](int have, int covers) {
        const double density = static_cast<double>(have) / covers;
        return density >= kDensity * 0.9 && density <= kDensity * 1.35;
    };
    return good(current_.width, view.width) && good(current_.height, view.height);
}

EyeSize OutputSizer::update(EyeSize source, EyeSize view, int columns, int rows, int64_t nowNs, bool exact) {
    if (source.empty()) return current_;
    const EyeSize wanted = ideal(source, view, columns, rows, exact);
    if (!(source == source_) || columns != columns_ || rows != rows_ || exact != exact_ || current_.empty()) {
        source_ = source;
        columns_ = columns;
        rows_ = rows;
        exact_ = exact;
        current_ = wanted;
        pendingSince_ = 0;
        return current_;
    }
    if (wanted == current_ || (!exact && stillGood(view))) {
        pendingSince_ = 0;
        return current_;
    }
    if (pendingSince_ == 0 || !(wanted == pending_)) {
        pending_ = wanted;
        pendingSince_ = std::max<int64_t>(nowNs, 1);
    } else if (nowNs - pendingSince_ >= kSettleNs) {
        current_ = wanted;
        pendingSince_ = 0;
    }
    return current_;
}

}  // namespace lp

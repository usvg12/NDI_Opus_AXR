#pragma once

#include <vector>

namespace lp {

/// Filter weights for resampling one axis, laid out as an RGBA32F texture `outSize` wide:
///   row 0:      first source texel, lowest and highest texel allowed, nearest taps as (first << 8 | last)
///   rows 1...:  four weights each
struct AxisPlan {
    int outSize = 0;
    int taps = 0;  ///< A multiple of four.
    int rows() const { return 1 + taps / 4; }
    std::vector<float> texels;
};

/// `eyes` is how many pictures lie side by side along this axis; samples never cross from one to another.
/// `sharpness` runs from 0 (Mitchell: soft, no ringing) to 1 (Lanczos-3).
AxisPlan planAxis(int inSize, int outSize, int eyes, float sharpness);

inline constexpr int kMaxScalerTaps = 32;

}  // namespace lp

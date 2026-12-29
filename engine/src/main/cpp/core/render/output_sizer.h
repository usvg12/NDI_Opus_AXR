#pragma once

#include <cstdint>

namespace lp {

struct EyeSize {
    int width = 0;
    int height = 0;
    bool empty() const { return width <= 0 || height <= 0; }
    bool operator==(const EyeSize&) const = default;
};

/// Chooses how many pixels to render for each eye.
///
/// The compositor resamples whatever it is given with a simple filter: fine when the picture is about as
/// dense as the display, but it shimmers when there are too many pixels and blurs when there are too few. Our
/// own filter is much better, so render slightly denser than the picture appears, and leave the compositor
/// only the last small step. When the source already fits, use it untouched.
///
/// A flat display is different: its pixels are not resampled, so there the view is matched exactly.
class OutputSizer {
public:
    struct Limits {
        int maxWidth = 8192;    ///< Of the whole surface, both eyes included.
        int maxHeight = 8192;
        int64_t maxPixels = 16'600'000;  ///< Two 4K pictures.
    };

    void setLimits(const Limits& limits) { limits_ = limits; }

    /// `source` is one eye's picture as sent; `view` is how many display pixels it covers, or empty if not
    /// known; `columns` and `rows` say how the eyes are packed. Returns the size to use for one eye now. A
    /// changed view only takes effect once it has settled, because changing size means new buffers. With `exact`,
    /// the result is as large as the view.
    EyeSize update(EyeSize source, EyeSize view, int columns, int rows, int64_t nowNs, bool exact = false);

    /// There are going to be new buffers anyway: do not wait for anything to settle.
    void restart() { current_ = {}; }

    /// When a pending change will take effect, or 0 if there is none.
    int64_t pendingUntilNs() const { return pendingSince_ ? pendingSince_ + kSettleNs : 0; }

    static constexpr int64_t kSettleNs = 700'000'000;

private:
    EyeSize ideal(EyeSize source, EyeSize view, int columns, int rows, bool exact) const;
    bool stillGood(EyeSize view) const;

    Limits limits_;
    EyeSize source_, current_, pending_;
    int columns_ = 0, rows_ = 0;
    bool exact_ = false;
    int64_t pendingSince_ = 0;
};

}  // namespace lp

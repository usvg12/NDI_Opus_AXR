#include "core/video/stereo_detector.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace lp {
namespace {

constexpr int kConfirmVotes = 4;
constexpr int kMaxVotes = 6;

// All of these are from measurements of photographs, of pairs made from them, of a real pair, and of test charts.
constexpr float kAlike = 0.65f;        // Pairs reach 0.75 even in deep scenes. Ordinary pictures: 95% are below 0.2.
constexpr float kDifferent = 0.35f;
constexpr double kMinDetail = 4;       // Mean square of the edges that count. Noise alone has less.
constexpr double kMaxDifference = 40;  // Mean difference in brightness: up to 20 for pairs, and 150 for colour bars.
constexpr double kMinDifference = 4;   // In a picture that is too dark to tell, there is less.
constexpr double kNoDifference = 0.05;  // The smallest thing with any depth makes more.
constexpr float kIdentical = 0.999f;
constexpr float kRepeating = 0.75f;
constexpr int kBlocksX = 4, kBlocksY = 3;

/// Where to find the brightness of pixel x: at `first` + x * `step` bytes. For deep formats that is the high byte.
std::pair<int, int> lumaLayout(PixelFormat format) {
    switch (format) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA:
        case PixelFormat::P216:
        case PixelFormat::PA16:
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: return {1, 2};
        case PixelFormat::NV12:
        case PixelFormat::I420:
        case PixelFormat::YV12:
        case PixelFormat::NA48:
        case PixelFormat::NB48: return {0, 1};
        case PixelFormat::BGRA:
        case PixelFormat::BGRX:
        case PixelFormat::RGBA:
        case PixelFormat::RGBX: return {1, 4};  // Green is close enough here.
    }
    return {0, 1};
}

/// The slope of the brightness, across and down. Only valid where all four neighbours exist.
struct Edges {
    std::array<int16_t, LumaThumbnail::kWidth * LumaThumbnail::kHeight> across{}, down{};

    explicit Edges(const LumaThumbnail& t) {
        for (int y = 1; y < LumaThumbnail::kHeight - 1; ++y) {
            for (int x = 1; x < LumaThumbnail::kWidth - 1; ++x) {
                const std::size_t i = indexOf(x, y);
                across[i] = static_cast<int16_t>(t.luma[i + 1] - t.luma[i - 1]);
                down[i] = static_cast<int16_t>(t.luma[i + LumaThumbnail::kWidth] - t.luma[i - LumaThumbnail::kWidth]);
            }
        }
    }
    static std::size_t indexOf(int x, int y) { return static_cast<std::size_t>(y * LumaThumbnail::kWidth + x); }
};

struct Area {
    int x, y, width, height;
};

/// How the edges in one part of the picture relate to those in another.
struct Relation {
    double product = 0, first = 0, second = 0;

    float likeness() const {
        const double scale = std::sqrt(first * second);
        return scale > 0 ? static_cast<float>(product / scale) : 0;
    }
    Relation& operator+=(const Relation& r) {
        product += r.product, first += r.first, second += r.second;
        return *this;
    }
};

Relation relate(const std::array<int16_t, LumaThumbnail::kWidth * LumaThumbnail::kHeight>& edges, Area area, int shiftX, int shiftY) {
    int64_t product = 0, first = 0, second = 0;
    for (int y = 0; y < area.height; ++y) {
        const int16_t* a = &edges[Edges::indexOf(area.x, area.y + y)];
        const int16_t* b = &edges[Edges::indexOf(area.x + shiftX, area.y + y + shiftY)];
        int32_t rowProduct = 0, rowFirst = 0, rowSecond = 0;
        for (int x = 0; x < area.width; ++x) {
            rowProduct += a[x] * b[x];
            rowFirst += a[x] * a[x];
            rowSecond += b[x] * b[x];
        }
        product += rowProduct, first += rowFirst, second += rowSecond;
    }
    return {static_cast<double>(product), static_cast<double>(first), static_cast<double>(second)};
}

int difference(const LumaThumbnail& t, Area area, int shiftX, int shiftY) {
    int sum = 0;
    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            sum += std::abs(t.luma[Edges::indexOf(x, y)] - t.luma[Edges::indexOf(x + shiftX, y + shiftY)]);
        }
    }
    return sum;
}

bool isWordChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

}  // namespace

const char* toString(StereoLayout layout) {
    switch (layout) {
        case StereoLayout::Mono: return "mono";
        case StereoLayout::SideBySide: return "sideBySide";
        case StereoLayout::TopBottom: return "topBottom";
    }
    return "?";
}

const char* toString(Projection projection) {
    switch (projection) {
        case Projection::Flat: return "flat";
        case Projection::Vr180: return "vr180";
        case Projection::Vr360: return "vr360";
    }
    return "?";
}

const char* toString(ContentGuess::Reason reason) {
    switch (reason) {
        case ContentGuess::Reason::None: return "none";
        case ContentGuess::Reason::Name: return "name";
        case ContentGuess::Reason::Picture: return "picture";
    }
    return "?";
}

LumaThumbnail makeThumbnail(const VideoFrame& frame) {
    LumaThumbnail t;
    const int w = frame.format.width, h = frame.format.height;
    if (!frame.data || w < LumaThumbnail::kWidth || h < LumaThumbnail::kHeight / 2) return t;
    constexpr int kSamples = 4;  // In either direction. With fewer, fine texture turns into noise.
    constexpr int kColumns = LumaThumbnail::kWidth * kSamples, kRows = LumaThumbnail::kHeight * kSamples;
    const auto [first, step] = lumaLayout(frame.format.pixel);
    std::array<int, kColumns> column;
    for (int i = 0; i < kColumns; ++i) column[static_cast<std::size_t>(i)] = first + step * ((2 * i + 1) * w / (2 * kColumns));
    for (int y = 0; y < LumaThumbnail::kHeight; ++y) {
        std::array<int, LumaThumbnail::kWidth> sum{};
        for (int i = y * kSamples; i < (y + 1) * kSamples; ++i) {
            const int line = (2 * i + 1) * h / (2 * kRows);
            const uint8_t* row = frame.data + static_cast<std::size_t>(frame.format.strideBytes) * static_cast<std::size_t>(line);
            for (std::size_t x = 0; x < sum.size(); ++x) {
                const int* at = &column[x * kSamples];
                sum[x] += row[at[0]] + row[at[1]] + row[at[2]] + row[at[3]];
            }
        }
        for (std::size_t x = 0; x < sum.size(); ++x) {
            t.luma[static_cast<std::size_t>(y) * LumaThumbnail::kWidth + x] = static_cast<uint8_t>(sum[x] / (kSamples * kSamples));
        }
    }
    return t;
}

ContentGuess guessFromName(std::string_view name) {
    ContentGuess guess;
    std::string previous;
    // A bare "180" or "360" is as likely to be a game console or a camera angle, so it needs a "VR" nearby.
    bool vr = false, half = false, whole = false;
    const auto consider = [&](const std::string& word) {
        const auto is = [&](std::initializer_list<const char*> options) {
            return std::any_of(options.begin(), options.end(), [&](const char* o) { return word == o; });
        };
        if (is({"SBS", "HSBS", "FSBS", "SBSH", "SBSF", "SBS3D", "3DSBS", "SIDEBYSIDE"}) ||
            (previous == "BY" && word == "SIDE")) {
            guess.layout = StereoLayout::SideBySide;
        } else if (is({"TB", "TAB", "HTAB", "FTAB", "HTB", "OU", "HOU", "FOU", "TOPBOTTOM", "OVERUNDER"}) ||
                   (previous == "TOP" && word == "BOTTOM") || (previous == "OVER" && word == "UNDER")) {
            guess.layout = StereoLayout::TopBottom;
        }
        if (is({"VR", "VR180", "180VR", "VR360", "360VR"})) vr = true;
        if (is({"180", "VR180", "180VR"})) half = true;
        if (is({"360", "VR360", "360VR"})) whole = true;
        if (is({"EQUIRECT", "EQUIRECTANGULAR"})) vr = whole = true;
        previous = word;
    };
    std::string word;
    for (char c : name) {
        if (isWordChar(c)) {
            word += static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
        } else if (!word.empty()) {
            consider(word);
            word.clear();
        }
    }
    if (!word.empty()) consider(word);
    if (vr && whole) guess.projection = Projection::Vr360;
    if (vr && half) guess.projection = Projection::Vr180;
    if (guess != ContentGuess{}) guess.reason = ContentGuess::Reason::Name;
    return guess;
}

std::optional<float> halvesLikeness(const LumaThumbnail& t, StereoLayout layout) {
    if (layout == StereoLayout::Mono) return std::nullopt;
    const bool sideBySide = layout == StereoLayout::SideBySide;
    const int eyeW = sideBySide ? LumaThumbnail::kWidth / 2 : LumaThumbnail::kWidth;
    const int eyeH = sideBySide ? LumaThumbnail::kHeight : LumaThumbnail::kHeight / 2;
    const int offsetX = sideBySide ? eyeW : 0, offsetY = sideBySide ? 0 : eyeH;
    const Edges edges(t);
    const auto& counting = sideBySide ? edges.across : edges.down;
    const auto& others = sideBySide ? edges.down : edges.across;

    const Area eye{1, 1, eyeW - 2, eyeH - 2};
    const double inPlace = static_cast<double>(difference(t, eye, offsetX, offsetY)) / (eye.width * eye.height);
    if (inPlace < kNoDifference || relate(counting, eye, offsetX, offsetY).likeness() > kIdentical) return std::nullopt;

    // Look for every block of the first eye's picture in the second's, up to 6% of the width to either side.
    const int reach = eyeW / 16;
    const Area inner{1 + reach, 1, eyeW - 2 * (1 + reach), eyeH - 2};
    Relation total;
    int64_t totalDifference = 0;
    for (int by = 0; by < kBlocksY; ++by) {
        for (int bx = 0; bx < kBlocksX; ++bx) {
            const int left = inner.width * bx / kBlocksX, right = inner.width * (bx + 1) / kBlocksX;
            const int top = inner.height * by / kBlocksY, bottom = inner.height * (by + 1) / kBlocksY;
            const Area block{inner.x + left, inner.y + top, right - left, bottom - top};
            Relation best;
            float bestLikeness = -2;
            int bestShift = 0;
            for (int d = -reach; d <= reach; ++d) {
                const Relation r = relate(counting, block, offsetX + d, offsetY);
                Relation all = r;
                all += relate(others, block, offsetX + d, offsetY);
                if (const float likeness = all.likeness(); likeness > bestLikeness) bestLikeness = likeness, best = r, bestShift = d;
            }
            total += best;
            totalDifference += difference(t, block, offsetX + bestShift, offsetY);
        }
    }
    const double cells = inner.width * inner.height;
    if (total.first < kMinDetail * cells || total.second < kMinDetail * cells) return std::nullopt;
    const double meanDifference = static_cast<double>(totalDifference) / cells;
    if (meanDifference > kMaxDifference) return 0.0f;
    const float likeness = total.likeness();
    if (likeness < kAlike) return meanDifference < kMinDifference ? std::nullopt : std::optional(likeness);

    // Does it repeat itself within one eye as well?
    const int length = sideBySide ? eyeW : eyeH;
    for (int shift = length / 8; shift <= length / 2; ++shift) {
        const int shiftX = sideBySide ? shift : 0, shiftY = sideBySide ? 0 : shift;
        const Relation r = relate(counting, {eye.x, eye.y, eye.width - shiftX, eye.height - shiftY}, shiftX, shiftY);
        if (r.likeness() > kRepeating) return std::nullopt;
    }
    return likeness;
}

void StereoDetector::reset(std::string_view sourceName) {
    fromName_ = guessFromName(sourceName);
    guess_ = fromName_;
    sideBySideVotes_ = topBottomVotes_ = 0;
}

bool StereoDetector::addFrame(const LumaThumbnail& thumbnail, int width, int pictureHeight) {
    if (fromName_.layout != StereoLayout::Mono) return false;  // The operator said what it is.
    if (width <= 0 || pictureHeight <= 0) return false;

    const std::optional<float> sideBySide = halvesLikeness(thumbnail, StereoLayout::SideBySide);
    const std::optional<float> topBottom = halvesLikeness(thumbnail, StereoLayout::TopBottom);
    if (!sideBySide && !topBottom) return false;  // A blank picture is evidence of nothing.

    const auto vote = [](int& votes, std::optional<float> likeness, std::optional<float> rival) {
        const bool alike = likeness >= kAlike, rivalAlike = rival >= kAlike;  // Never true for nullopt.
        if (alike && !rivalAlike) votes = std::min(votes + 1, kMaxVotes);
        else if (!alike && (rivalAlike || likeness.value_or(1) < kDifferent)) votes = std::max(votes - 1, 0);
    };
    vote(sideBySideVotes_, sideBySide, topBottom);
    vote(topBottomVotes_, topBottom, sideBySide);

    ContentGuess next = guess_;
    if (sideBySideVotes_ >= kConfirmVotes && sideBySideVotes_ >= topBottomVotes_) {
        next.layout = StereoLayout::SideBySide;
    } else if (topBottomVotes_ >= kConfirmVotes) {
        next.layout = StereoLayout::TopBottom;
    } else if (sideBySideVotes_ == 0 && topBottomVotes_ == 0) {
        next.layout = StereoLayout::Mono;
    }
    next.reason = next.layout != StereoLayout::Mono ? ContentGuess::Reason::Picture : fromName_.reason;
    const bool changed = next != guess_;
    guess_ = next;
    return changed;
}

float eyeAspectRatio(int width, int pictureHeight, float pictureAspect, StereoLayout layout) {
    if (width <= 0 || pictureHeight <= 0) return 16.0f / 9.0f;
    constexpr float kLongest = 200;  // Strips of LEDs can be long, but the other side must not disappear.
    const float storage = std::clamp(static_cast<float>(width) / static_cast<float>(pictureHeight), 1 / kLongest, kLongest);
    const bool plausible = pictureAspect > 0.1f && pictureAspect < 20.0f;
    const float whole = plausible ? pictureAspect : storage;
    if (layout == StereoLayout::Mono) return whole;

    const float full = layout == StereoLayout::SideBySide ? whole / 2 : whole * 2;
    const float squeezed = whole;
    const auto strangeness = [](float aspect) { return std::abs(std::log(aspect / 1.6f)); };
    return strangeness(full) <= strangeness(squeezed) ? full : squeezed;
}

}  // namespace lp

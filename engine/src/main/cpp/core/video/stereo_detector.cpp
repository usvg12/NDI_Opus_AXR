#include "core/video/stereo_detector.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace lp {
namespace {

constexpr int kConfirmVotes = 4;
constexpr int kMaxVotes = 6;
constexpr float kAlike = 0.72f;
constexpr float kDifferent = 0.35f;
constexpr int kMaxDisparity = 4;     // Thumbnail columns: about 6% of one eye's width.
constexpr float kMinDetail = 9.0f;   // Mean squared edge strength.

uint8_t lumaAt(const VideoFrame& f, int x, int y) {
    const auto stride = static_cast<std::size_t>(f.format.strideBytes);
    const uint8_t* row = f.data + stride * static_cast<std::size_t>(y);
    switch (f.format.pixel) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA: return row[x * 2 + 1];
        case PixelFormat::P216:
        case PixelFormat::PA16:
        case PixelFormat::NA4G:
        case PixelFormat::NB4G: return row[x * 2 + 1];  // The high byte of a little-endian sample.
        case PixelFormat::NV12:
        case PixelFormat::I420:
        case PixelFormat::YV12:
        case PixelFormat::NA48:
        case PixelFormat::NB48: return row[x];
        case PixelFormat::BGRA:
        case PixelFormat::BGRX:
        case PixelFormat::RGBA:
        case PixelFormat::RGBX: return row[x * 4 + 1];  // Green is close enough to luma here.
    }
    return 0;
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
    // Four spread-out samples per cell keep fine texture from aliasing into noise.
    static constexpr float kOffsets[4][2] = {{0.2f, 0.3f}, {0.7f, 0.2f}, {0.3f, 0.8f}, {0.8f, 0.7f}};
    const float cellW = static_cast<float>(w) / LumaThumbnail::kWidth;
    const float cellH = static_cast<float>(h) / LumaThumbnail::kHeight;
    for (int y = 0; y < LumaThumbnail::kHeight; ++y) {
        for (int x = 0; x < LumaThumbnail::kWidth; ++x) {
            int sum = 0;
            for (const auto& o : kOffsets) {
                const int px = std::min(static_cast<int>((static_cast<float>(x) + o[0]) * cellW), w - 1);
                const int py = std::min(static_cast<int>((static_cast<float>(y) + o[1]) * cellH), h - 1);
                sum += lumaAt(frame, px, py);
            }
            t.luma[static_cast<std::size_t>(y * LumaThumbnail::kWidth + x)] = static_cast<uint8_t>(sum / 4);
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

float halvesSimilarity(const LumaThumbnail& t, StereoLayout layout) {
    if (layout == StereoLayout::Mono) return 0;
    const bool sideBySide = layout == StereoLayout::SideBySide;
    const int eyeW = sideBySide ? LumaThumbnail::kWidth / 2 : LumaThumbnail::kWidth;
    const int eyeH = sideBySide ? LumaThumbnail::kHeight : LumaThumbnail::kHeight / 2;
    const int offsetX = sideBySide ? eyeW : 0;
    const int offsetY = sideBySide ? 0 : eyeH;

    const auto gradient = [&](int x, int y, float& gx, float& gy) {
        gx = t.at(x + 1, y) - t.at(x - 1, y);
        gy = t.at(x, y + 1) - t.at(x, y - 1);
    };

    float best = 0;
    for (int d = -kMaxDisparity; d <= kMaxDisparity; ++d) {
        double cross = 0, first = 0, second = 0;
        int n = 0;
        for (int y = 1; y < eyeH - 1; ++y) {
            for (int x = 1 + kMaxDisparity; x < eyeW - 1 - kMaxDisparity; ++x) {
                float ax, ay, bx, by;
                gradient(x, y, ax, ay);
                gradient(offsetX + x + d, offsetY + y, bx, by);
                cross += static_cast<double>(ax * bx + ay * by);
                first += static_cast<double>(ax * ax + ay * ay);
                second += static_cast<double>(bx * bx + by * by);
                ++n;
            }
        }
        if (first / n < kMinDetail || second / n < kMinDetail) continue;
        best = std::max(best, static_cast<float>(cross / std::sqrt(first * second)));
    }
    return best;
}

void StereoDetector::reset(std::string_view sourceName) {
    fromName_ = guessFromName(sourceName);
    guess_ = fromName_;
    sideBySideVotes_ = topBottomVotes_ = 0;
}

bool StereoDetector::addFrame(const LumaThumbnail& thumbnail, int width, int pictureHeight) {
    if (fromName_.layout != StereoLayout::Mono) return false;  // The operator said what it is.
    if (width <= 0 || pictureHeight <= 0) return false;

    const float sideBySide = halvesSimilarity(thumbnail, StereoLayout::SideBySide);
    const float topBottom = halvesSimilarity(thumbnail, StereoLayout::TopBottom);
    if (sideBySide == 0 && topBottom == 0) return false;  // A blank picture is evidence of nothing.

    const auto vote = [](int& votes, float score, float rival) {
        if (score >= kAlike && score > rival) votes = std::min(votes + 1, kMaxVotes);
        else if (score < kDifferent || rival > score) votes = std::max(votes - 1, 0);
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
    const float storage = static_cast<float>(width) / static_cast<float>(pictureHeight);
    const bool plausible = pictureAspect > 0.1f && pictureAspect < 20.0f;
    const float whole = plausible ? pictureAspect : storage;
    if (layout == StereoLayout::Mono) return whole;

    const float full = layout == StereoLayout::SideBySide ? whole / 2 : whole * 2;
    const float squeezed = whole;
    const auto strangeness = [](float aspect) { return std::abs(std::log(aspect / 1.6f)); };
    return strangeness(full) <= strangeness(squeezed) ? full : squeezed;
}

}  // namespace lp

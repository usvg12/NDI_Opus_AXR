#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/video/video_frame.h"

namespace lp {

enum class StereoLayout : uint8_t { Mono = 0, SideBySide = 1, TopBottom = 2 };
enum class Projection : uint8_t { Flat = 0, Vr180 = 1, Vr360 = 2 };

struct ContentGuess {
    enum class Reason : uint8_t { None = 0, Name = 1, Picture = 2 };
    StereoLayout layout = StereoLayout::Mono;
    Projection projection = Projection::Flat;
    Reason reason = Reason::None;
    bool operator==(const ContentGuess&) const = default;
};

const char* toString(StereoLayout layout);
const char* toString(Projection projection);
const char* toString(ContentGuess::Reason reason);

/// A coarse luma image, cheap enough to take on the capture thread.
struct LumaThumbnail {
    static constexpr int kWidth = 128;
    static constexpr int kHeight = 72;
    std::array<uint8_t, static_cast<std::size_t>(kWidth * kHeight)> luma{};
    float at(int x, int y) const { return luma[static_cast<std::size_t>(y * kWidth + x)]; }
};

LumaThumbnail makeThumbnail(const VideoFrame& frame);

/// Hints in a source name such as "CAM 1 (Stage SBS)" or "Rig_VR180_TB". Only whole words count, so a
/// "STUDIO" or "OUTPUT" is not mistaken for "OU".
ContentGuess guessFromName(std::string_view sourceName);

/// How alike the two halves of the picture are: about 1 for a stereo pair, about 0 for ordinary pictures.
///
/// Compares edges rather than brightness, because two halves of one landscape are equally bright but do not
/// have the same outlines. Of these only the ones that a shift from one half to the other would displace: a
/// horizon is the same on the left and on the right in any picture. Every part of the picture may have a
/// disparity of its own, as it does in a scene with depth.
///
/// Returns nullopt for a picture that cannot tell. That is one with too little detail, one whose halves are
/// identical, which two cameras never deliver but test charts do, and a pattern that repeats itself anyway.
std::optional<float> halvesLikeness(const LumaThumbnail& thumbnail, StereoLayout layout);

/// Combines the name with evidence from the picture. The picture must agree with itself for about a second
/// before the guess changes, in either direction.
class StereoDetector {
public:
    void reset(std::string_view sourceName);
    /// Returns true if the guess changed.
    bool addFrame(const LumaThumbnail& thumbnail, int width, int pictureHeight);
    const ContentGuess& guess() const { return guess_; }

private:
    ContentGuess fromName_;
    ContentGuess guess_;
    int sideBySideVotes_ = 0;
    int topBottomVotes_ = 0;
};

/// Width divided by height of what one eye should see.
///
/// Stereo frames either carry two full pictures or two that were squeezed to fit a standard frame, and nothing
/// says which. Whichever reading gives a normally proportioned picture is the right one.
float eyeAspectRatio(int width, int pictureHeight, float pictureAspect, StereoLayout layout);

}  // namespace lp

#pragma once

#include <cstdint>

#include "core/video/video_frame.h"

namespace lp {

/// Where received frames go to be shown.
class FrameSink {
public:
    virtual ~FrameSink() = default;
    /// Shows the frame at `dueNs`, or at once if that is 0. Must return quickly: the caller is receiving.
    virtual void submit(VideoFrame frame, int64_t dueNs) = 0;
    /// Goes back to an empty picture.
    virtual void clear() = 0;
    /// Gives back frames that have not been shown yet, without touching the picture.
    virtual void releasePending() = 0;
};

}  // namespace lp

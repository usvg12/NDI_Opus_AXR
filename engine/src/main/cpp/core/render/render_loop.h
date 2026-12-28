#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/base/stats.h"
#include "core/base/worker.h"
#include "core/render/color_plan.h"
#include "core/render/gpu.h"
#include "core/render/output_sizer.h"
#include "core/render/surface_target.h"
#include "core/render/video_renderer.h"
#include "core/video/frame_sink.h"

namespace lp {

struct RenderOptions {
    PictureSettings picture;
    bool allowHdr = true;  ///< False: always tone map to SDR.
    bool operator==(const RenderOptions&) const = default;
};

struct RenderStats {
    int64_t shown = 0;       ///< Frames that reached the surface.
    int64_t superseded = 0;  ///< Frames replaced by a newer one before they were drawn.
    double shownPerSecond = 0;
    SampleWindow::Summary latencyMs;  ///< From leaving the NDI runtime to finished on the GPU.
    SampleWindow::Summary uploadMs;
    SampleWindow::Summary gpuMs;
    int width = 0, height = 0;  ///< Of the surface.
    int bits = 0;
    SurfaceEncoding encoding = SurfaceEncoding::Srgb;
    bool mailbox = false;
    std::string device;
    int recoveries = 0;     ///< Times something in the graphics stack failed and was rebuilt.
    std::string lastError;
    bool failed = false;    ///< Gave up; a new window makes it try again.
};

/// Owns the GPU and the only thread that touches it.
///
/// Frames, windows and settings arrive from other threads at any time and in any order. Whatever happens to
/// one of them, the others keep working: frames may come before there is a window, a window may vanish in
/// mid-frame, and the whole device may be lost and rebuilt.
class RenderLoop final : public FrameSink {
public:
    struct ShownFrame {
        uint64_t sequence;
        int64_t arrivalNs, dueNs, presentedNs, finishedNs;
    };

    struct Config {
        std::string pipelineCachePath;
        bool validation = false;
        /// After each new frame has been handed to the compositor. Runs on the render thread.
        std::function<void(const ShownFrame&)> onShown;
        /// How long the last frame took and how long it could have taken, for performance hints.
        std::function<void(int64_t workNs, int64_t budgetNs)> onWork;
        /// For tests: runs on the render thread whenever a device has been created.
        std::function<void(Gpu&)> onGpuCreated;
    };

    explicit RenderLoop(Config config);
    ~RenderLoop() override;
    RenderLoop(const RenderLoop&) = delete;
    RenderLoop& operator=(const RenderLoop&) = delete;

    /// Changes where pictures go; null for nowhere. When this returns, the previous window is no longer in use
    /// and may be destroyed.
    void setWindow(std::shared_ptr<PresentationWindow> window);
    void setOptions(const RenderOptions& options);
    /// Changes some of them in one step, so that two threads changing different ones do not undo each other.
    void changeOptions(const std::function<void(RenderOptions&)>& change);
    RenderOptions options() const;
    /// How many display pixels one eye's picture covers; empty if not known.
    void setViewSize(EyeSize view);

    /// A frame that is overtaken by a newer one is never drawn, so this cannot build up a backlog.
    void submit(VideoFrame frame, int64_t dueNs = 0) override;
    void clear() override;
    void releasePending() override;

    RenderStats stats() const;

private:
    struct Queued {
        VideoFrame frame;
        int64_t dueNs;
    };
    struct FrameInfo {
        uint64_t sequence = 0;
        int64_t arrivalNs = 0, dueNs = 0, intervalNs = 0;
        double hz = 0;  ///< Frames per second, or 0 if the source does not keep to any rate.
    };

    void run();
    void step();
    void waitForWork(std::unique_lock<std::mutex>& lock);
    void adoptWindow(std::unique_lock<std::mutex>& lock);
    bool draw(const RenderOptions& options, EyeSize size, bool blank, int64_t workStartNs);
    SurfaceTarget::Wish wishFor(const RenderOptions& options, EyeSize size) const;
    void createGpu();
    void destroyGpu();
    void recover(const std::string& message, bool surfaceOnly);
    std::size_t trimInbox(std::vector<Queued>& discarded);

    const Config config_;

    mutable std::mutex mutex_;  // Guards everything down to the blank line.
    std::condition_variable wake_;
    std::condition_variable adopted_;
    std::shared_ptr<PresentationWindow> nextWindow_;
    uint64_t windowTicket_ = 0, adoptedTicket_ = 0;
    RenderOptions options_;
    EyeSize view_;
    std::deque<Queued> inbox_;
    bool dirty_ = false;
    bool clear_ = false;
    int64_t retryAtNs_ = 0;  ///< Do nothing before this, after a failure.

    // Render thread only.
    std::unique_ptr<Gpu> gpu_;
    std::unique_ptr<VideoRenderer> renderer_;
    std::unique_ptr<SurfaceTarget> target_;
    std::shared_ptr<PresentationWindow> window_;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    VkFence finished_ = VK_NULL_HANDLE;
    VkQueryPool queries_ = VK_NULL_HANDLE;
    OutputSizer sizer_;
    FrameInfo newest_;
    bool hasNewFrame_ = false;
    EyeSize drawnSize_;
    bool blank_ = true;          ///< The surface shows, or should show, nothing.
    bool conservative_ = false;  ///< A surface could not be created as wished: stick to what always works.
    float hintedRate_ = 0;
    std::size_t savedPipelines_ = 0;
    int failures_ = 0;
    int64_t firstFailureNs_ = 0;

    mutable std::mutex statsMutex_;
    RenderStats stats_;
    RateMeter shownRate_;
    SampleWindow latency_, upload_, gpuTime_;

    Worker worker_;  // Last, so that the thread stops before anything it uses goes away.
};

}  // namespace lp

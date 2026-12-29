#pragma once

#include <memory>
#include <vector>

#include "core/render/color_plan.h"
#include "core/render/gpu.h"
#include "core/video/color.h"

namespace lp {

/// Something to present into. On Android it holds an ANativeWindow; host tests use a headless one.
class PresentationWindow {
public:
    virtual ~PresentationWindow() = default;
    virtual VkSurfaceKHR createSurface(const Gpu& gpu) = 0;  ///< Throws GpuError.
    /// Android reports a made-up limit of 4096 but takes any size the GPU can draw.
    virtual bool ignoresReportedSizeLimit() const { return false; }
    /// How often new pictures are going to come; 0 for no particular rate, which is also the default.
    virtual void setFrameRate(float /*hz*/) {}
};

/// The swapchain: which buffers we draw into and how they reach the compositor.
///
/// Buffers are presented in "mailbox" mode, where a new picture replaces one that has not been shown yet, so
/// a picture is never held up behind older ones.
class SurfaceTarget {
public:
    SurfaceTarget(const Gpu& gpu, std::shared_ptr<PresentationWindow> window);
    ~SurfaceTarget();
    SurfaceTarget(const SurfaceTarget&) = delete;
    SurfaceTarget& operator=(const SurfaceTarget&) = delete;

    struct Wish {
        VkExtent2D extent{};
        bool alpha = false;
        Transfer transfer = Transfer::Sdr;  ///< Of the source, or Sdr to have HDR tone mapped.
        Primaries primaries = Primaries::Bt709;
        float peakNits = 1000;
        bool operator==(const Wish& o) const {
            return extent.width == o.extent.width && extent.height == o.extent.height && alpha == o.alpha &&
                   transfer == o.transfer && primaries == o.primaries && peakNits == o.peakNits;
        }
    };

    struct Choice {
        VkSurfaceFormatKHR surface{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        SurfaceEncoding encoding = SurfaceEncoding::Srgb;
        int bits = 8;
    };
    /// Which of the formats that a window offers suits `wish` best. `colorSpaces`: VK_EXT_swapchain_colorspace is there.
    static Choice choose(const std::vector<VkSurfaceFormatKHR>& offered, bool colorSpaces, const Wish& wish);

    /// Makes the swapchain suit `wish`; does nothing if it already does. The GPU must be idle.
    void configure(const Wish& wish);

    enum class Status {
        Ok,
        Busy,       ///< No buffer came free in time. Try again later.
        OutOfDate,  ///< configure() must run before the next attempt.
    };

    struct Slot {
        uint32_t index = 0;
        VkImageView view = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;  ///< Wait for this before drawing.
        VkSemaphore drawn = VK_NULL_HANDLE;     ///< Signal this when done.
    };
    Status acquire(uint64_t timeoutNs, Slot& slot);
    Status present(const Slot& slot);

    PresentationWindow& window() const { return *window_; }
    VkFormat format() const { return choice_.surface.format; }
    VkExtent2D extent() const { return extent_; }
    SurfaceEncoding encoding() const { return choice_.encoding; }
    int bits() const { return choice_.bits; }
    bool isMailbox() const { return mailbox_; }
    int bufferCount() const { return static_cast<int>(buffers_.size()); }
    /// Goes up each time the swapchain is replaced.
    int generation() const { return generation_; }

private:
    struct Buffer {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkSemaphore drawn = VK_NULL_HANDLE;
    };

    void create(const Wish& wish, const Choice& choice, VkExtent2D extent);
    void destroyBuffers();

    const Gpu& gpu_;
    std::shared_ptr<PresentationWindow> window_;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    std::vector<VkSurfaceFormatKHR> formats_;
    bool mailbox_ = false;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<Buffer> buffers_;
    VkSemaphore acquired_ = VK_NULL_HANDLE;
    Wish wish_;
    Choice choice_;
    VkExtent2D extent_{};
    bool outOfDate_ = false;
    int generation_ = 0;
};

}  // namespace lp

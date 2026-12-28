#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/render/vk_api.h"

namespace lp {

/// Thrown when a Vulkan call fails. The render loop catches it in one place and rebuilds whatever the error
/// invalidated, so nothing in between needs its own recovery path.
class GpuError : public std::runtime_error {
public:
    GpuError(VkResult result, const char* what)
        : std::runtime_error(std::string(what) + ": " + toString(result)), result_(result) {}
    VkResult result() const { return result_; }
    bool surfaceLost() const {
        return result_ == VK_ERROR_SURFACE_LOST_KHR || result_ == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
    }

private:
    VkResult result_;
};

inline void vkCheck(VkResult result, const char* what) {
    if (result < 0) throw GpuError(result, what);
}

/// The instance, device and queue, plus the few helpers everything else is built from. Used from one thread.
class Gpu {
public:
    struct Options {
        std::string pipelineCachePath;  ///< Empty: do not persist.
        bool validation = false;
        bool presentation = true;       ///< False for off-screen rendering only.
        std::function<void(Gpu&)> onDevice;  ///< For tests: called before anything is made with the device.
    };

    explicit Gpu(const Options& options);  ///< Throws GpuError.
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    VkApi vk;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties{};
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    VkSampler nearestSampler = VK_NULL_HANDLE;
    bool hasColorSpaces = false;   ///< VK_EXT_swapchain_colorspace
    bool hasHdrMetadata = false;   ///< VK_EXT_hdr_metadata
    bool hasTimestamps = false;

    uint32_t memoryType(uint32_t allowed, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) const;

    /// Writes the pipeline cache out, if it was given a path and there is anything new in it. Failures are ignored:
    /// it is only a cache.
    void savePipelineCache();

    /// Problems reported by the validation layers so far, in this process. Tests require it to stay at zero.
    static int validationErrors() { return validationErrors_.load(); }

private:
    void createInstance(const Options& options);
    void createDevice(const Options& options);
    void createPipelineCache();
    std::size_t pipelineCacheSize() const;
    void destroy();

    static VKAPI_ATTR VkBool32 VKAPI_CALL onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                    VkDebugUtilsMessageTypeFlagsEXT type,
                                                    const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);

    std::string pipelineCachePath_;
    std::size_t savedSize_ = 0;  ///< pipelineCacheSize() when the file was last read or written.
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    static std::atomic<int> validationErrors_;
};

/// Where devices come from. One that is handed back waits here for the next to need one, as long as others are in use.
///
/// The next one is spared the time it takes to set one up. And no device is destroyed while another is drawing, unless
/// it has failed: any app may do that, but Google's emulator crashes (seen with version 37.3.10).
class GpuPool {
public:
    explicit GpuPool(Gpu::Options options) : options_(std::move(options)) {}

    std::unique_ptr<Gpu> take();  ///< Throws GpuError.
    /// Everything made with it must be gone. Pass `usable` = false if it has failed.
    void giveBack(std::unique_ptr<Gpu> gpu, bool usable);
    std::size_t spare() const;

private:
    const Gpu::Options options_;
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<Gpu>> spare_;
    int inUse_ = 0;
};

/// A buffer in host-visible memory, mapped for as long as it exists.
class HostBuffer {
public:
    HostBuffer(const Gpu& gpu, VkDeviceSize size, VkBufferUsageFlags usage, bool readBack = false);
    ~HostBuffer();
    HostBuffer(const HostBuffer&) = delete;
    HostBuffer& operator=(const HostBuffer&) = delete;

    VkBuffer handle() const { return buffer_; }
    uint8_t* data() const { return data_; }
    VkDeviceSize size() const { return size_; }

private:
    const Gpu& gpu_;
    const VkDeviceSize size_;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    uint8_t* data_ = nullptr;
};

/// A 2D colour image with one view. Remembers how it was last used, so transitions cannot name the wrong state.
class GpuImage {
public:
    GpuImage(const Gpu& gpu, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage);
    ~GpuImage();
    GpuImage(const GpuImage&) = delete;
    GpuImage& operator=(const GpuImage&) = delete;

    VkImage handle() const { return image_; }
    VkImageView view() const { return view_; }
    VkFormat format() const { return format_; }
    VkExtent2D extent() const { return extent_; }

    enum class Use { Undefined, CopyTarget, CopySource, Sampled, Attachment };
    /// Records a barrier from the last use to the next. `discard` drops the contents, which is cheaper.
    void transition(VkCommandBuffer cmd, Use next, bool discard = false);
    Use lastUse() const { return use_; }

private:
    const Gpu& gpu_;
    const VkFormat format_;
    const VkExtent2D extent_;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    Use use_ = Use::Undefined;
};

/// Recreates `image` if it does not exist or has the wrong format or size. Returns true if it did.
bool ensureImage(const Gpu& gpu, std::unique_ptr<GpuImage>& image, VkFormat format, VkExtent2D extent,
                 VkImageUsageFlags usage);

}  // namespace lp

#include "core/render/surface_target.h"

#include <algorithm>
#include <utility>

#include "core/base/log.h"

namespace lp {
namespace {

constexpr const char* kTag = "Surface";

VkCompositeAlphaFlagBitsKHR pickCompositeAlpha(VkCompositeAlphaFlagsKHR supported) {
    // INHERIT is what Android offers for a window whose blending is decided elsewhere, as SceneCore's is.
    for (const auto mode : {VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
                            VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR}) {
        if (supported & mode) return mode;
    }
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

VkSemaphore createSemaphore(const Gpu& gpu) {
    const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore semaphore = VK_NULL_HANDLE;
    vkCheck(gpu.vk.CreateSemaphore(gpu.device, &info, nullptr, &semaphore), "vkCreateSemaphore");
    return semaphore;
}

}  // namespace

SurfaceTarget::SurfaceTarget(const Gpu& gpu, std::shared_ptr<PresentationWindow> window)
    : gpu_(gpu), window_(std::move(window)) {
    const VkApi& vk = gpu.vk;
    surface_ = window_->createSurface(gpu);
    try {
        VkBool32 supported = VK_FALSE;
        vkCheck(vk.GetPhysicalDeviceSurfaceSupportKHR(gpu.physicalDevice, gpu.queueFamily, surface_, &supported),
                "vkGetPhysicalDeviceSurfaceSupportKHR");
        if (!supported) throw GpuError(VK_ERROR_FEATURE_NOT_PRESENT, "this GPU cannot present to the window");

        uint32_t count = 0;
        vkCheck(vk.GetPhysicalDeviceSurfaceFormatsKHR(gpu.physicalDevice, surface_, &count, nullptr), "surface formats");
        formats_.resize(count);
        vkCheck(vk.GetPhysicalDeviceSurfaceFormatsKHR(gpu.physicalDevice, surface_, &count, formats_.data()), "surface formats");
        formats_.resize(count);
        if (formats_.empty()) throw GpuError(VK_ERROR_FORMAT_NOT_SUPPORTED, "the window offers no formats");

        vkCheck(vk.GetPhysicalDeviceSurfacePresentModesKHR(gpu.physicalDevice, surface_, &count, nullptr), "present modes");
        std::vector<VkPresentModeKHR> modes(count);
        vkCheck(vk.GetPhysicalDeviceSurfacePresentModesKHR(gpu.physicalDevice, surface_, &count, modes.data()), "present modes");
        modes.resize(count);
        mailbox_ = std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end();
        acquired_ = createSemaphore(gpu);
    } catch (...) {
        vk.DestroySurfaceKHR(gpu.instance, surface_, nullptr);
        throw;
    }
}

SurfaceTarget::~SurfaceTarget() {
    const VkApi& vk = gpu_.vk;
    // Also waits for the presentation engine to be finished with our semaphores.
    vk.DeviceWaitIdle(gpu_.device);
    destroyBuffers();
    vk.DestroySemaphore(gpu_.device, acquired_, nullptr);
    if (swapchain_) vk.DestroySwapchainKHR(gpu_.device, swapchain_, nullptr);
    vk.DestroySurfaceKHR(gpu_.instance, surface_, nullptr);
}

void SurfaceTarget::destroyBuffers() {
    for (const Buffer& b : buffers_) {
        gpu_.vk.DestroySemaphore(gpu_.device, b.drawn, nullptr);
        gpu_.vk.DestroyImageView(gpu_.device, b.view, nullptr);
    }
    buffers_.clear();
}

SurfaceTarget::Choice SurfaceTarget::choose(const std::vector<VkSurfaceFormatKHR>& offered, bool colorSpaces, const Wish& wish) {
    const auto offers = [&](VkFormat format, VkColorSpaceKHR space) {
        return std::any_of(offered.begin(), offered.end(), [&](const VkSurfaceFormatKHR& f) { return f.format == format && f.colorSpace == space; });
    };
    constexpr VkFormat kTen = VK_FORMAT_A2B10G10R10_UNORM_PACK32, kEight = VK_FORMAT_R8G8B8A8_UNORM;
    if (colorSpaces && !wish.alpha) {
        // HDR needs ten bits, and two bits of alpha are not enough to cut anything out with.
        if (wish.transfer == Transfer::Hlg && offers(kTen, VK_COLOR_SPACE_HDR10_HLG_EXT)) {
            return {{kTen, VK_COLOR_SPACE_HDR10_HLG_EXT}, SurfaceEncoding::Hlg, 10};
        }
        if (wish.transfer != Transfer::Sdr && offers(kTen, VK_COLOR_SPACE_HDR10_ST2084_EXT)) {
            return {{kTen, VK_COLOR_SPACE_HDR10_ST2084_EXT}, SurfaceEncoding::Hdr10, 10};
        }
    }
    if (colorSpaces && wish.primaries == Primaries::Bt2020) {
        for (const auto& [format, bits] : {std::pair{kTen, 10}, {kEight, 8}}) {
            if (wish.alpha && format == kTen) continue;
            if (offers(format, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT)) {
                return {{format, VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT}, SurfaceEncoding::DisplayP3, bits};
            }
        }
    }
    constexpr VkColorSpaceKHR kSrgb = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    if (!wish.alpha && offers(kTen, kSrgb)) return {{kTen, kSrgb}, SurfaceEncoding::Srgb, 10};
    if (offers(kEight, kSrgb)) return {{kEight, kSrgb}, SurfaceEncoding::Srgb, 8};
    if (offers(VK_FORMAT_B8G8R8A8_UNORM, kSrgb)) return {{VK_FORMAT_B8G8R8A8_UNORM, kSrgb}, SurfaceEncoding::Srgb, 8};
    return {offered.front(), SurfaceEncoding::Srgb, 8};
}

void SurfaceTarget::configure(const Wish& wish) {
    if (swapchain_ && !outOfDate_ && wish == wish_) return;
    const Choice choice = choose(formats_, gpu_.hasColorSpaces, wish);
    VkExtent2D extent = wish.extent;
    const uint32_t most = gpu_.properties.limits.maxImageDimension2D;
    extent.width = std::clamp(extent.width, 1u, most);
    extent.height = std::clamp(extent.height, 1u, most);
    const bool same = swapchain_ && !outOfDate_ && choice.surface.format == choice_.surface.format &&
                      choice.surface.colorSpace == choice_.surface.colorSpace &&
                      (!isHdr(choice.encoding) || wish.peakNits == wish_.peakNits) && extent.width == extent_.width &&
                      extent.height == extent_.height;
    if (!same) create(wish, choice, extent);
    wish_ = wish;
}

void SurfaceTarget::create(const Wish& wish, const Choice& choice, VkExtent2D extent) {
    const VkApi& vk = gpu_.vk;
    VkSurfaceCapabilitiesKHR caps;
    vkCheck(vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_.physicalDevice, surface_, &caps), "surface capabilities");
    if (!window_->ignoresReportedSizeLimit()) {
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, std::max(caps.minImageExtent.width, caps.maxImageExtent.width));
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, std::max(caps.minImageExtent.height, caps.maxImageExtent.height));
    }

    vk.DeviceWaitIdle(gpu_.device);
    destroyBuffers();

    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface_;
    // One being shown, one waiting, one being drawn, and one spare so that drawing never waits for the others.
    info.minImageCount = std::max(caps.minImageCount + 1, 4u);
    if (caps.maxImageCount > 0) info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    info.imageFormat = choice.surface.format;
    info.imageColorSpace = choice.surface.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    info.compositeAlpha = pickCompositeAlpha(caps.supportedCompositeAlpha);
    info.presentMode = mailbox_ ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    info.oldSwapchain = swapchain_;
    VkSwapchainKHR next = VK_NULL_HANDLE;
    const VkResult result = vk.CreateSwapchainKHR(gpu_.device, &info, nullptr, &next);
    if (swapchain_) vk.DestroySwapchainKHR(gpu_.device, swapchain_, nullptr);  // Retired either way.
    swapchain_ = next;
    vkCheck(result, "vkCreateSwapchainKHR");

    uint32_t count = 0;
    vkCheck(vk.GetSwapchainImagesKHR(gpu_.device, swapchain_, &count, nullptr), "vkGetSwapchainImagesKHR");
    std::vector<VkImage> images(count);
    vkCheck(vk.GetSwapchainImagesKHR(gpu_.device, swapchain_, &count, images.data()), "vkGetSwapchainImagesKHR");
    for (VkImage image : images) {
        buffers_.push_back({image, VK_NULL_HANDLE, VK_NULL_HANDLE});
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = choice.surface.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCheck(vk.CreateImageView(gpu_.device, &view, nullptr, &buffers_.back().view), "vkCreateImageView");
        buffers_.back().drawn = createSemaphore(gpu_);
    }

    if (isHdr(choice.encoding) && gpu_.hasHdrMetadata && vk.SetHdrMetadataEXT) {
        VkHdrMetadataEXT hdr{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
        hdr.displayPrimaryRed = {0.708f, 0.292f};
        hdr.displayPrimaryGreen = {0.170f, 0.797f};
        hdr.displayPrimaryBlue = {0.131f, 0.046f};
        hdr.whitePoint = {0.3127f, 0.3290f};
        hdr.maxLuminance = wish.peakNits;
        hdr.minLuminance = 0.005f;
        hdr.maxContentLightLevel = wish.peakNits;
        hdr.maxFrameAverageLightLevel = std::min(400.0f, wish.peakNits);
        vk.SetHdrMetadataEXT(gpu_.device, 1, &swapchain_, &hdr);
    }

    choice_ = choice;
    extent_ = extent;
    outOfDate_ = false;
    ++generation_;
    LP_LOGI(kTag, "%ux%u %s, %d bit, %u buffers, %s", extent.width, extent.height, toString(choice.encoding), choice.bits, count,
            mailbox_ ? "mailbox" : "fifo");
}

SurfaceTarget::Status SurfaceTarget::acquire(uint64_t timeoutNs, Slot& slot) {
    if (!swapchain_ || outOfDate_) return Status::OutOfDate;
    uint32_t index = 0;
    const VkResult result = gpu_.vk.AcquireNextImageKHR(gpu_.device, swapchain_, timeoutNs, acquired_, VK_NULL_HANDLE, &index);
    if (result == VK_TIMEOUT || result == VK_NOT_READY) return Status::Busy;
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        outOfDate_ = true;
        return Status::OutOfDate;
    }
    vkCheck(result, "vkAcquireNextImageKHR");  // "Suboptimal" is a success: Android says it for a mere rotation.
    slot = {index, buffers_[index].view, acquired_, buffers_[index].drawn};
    return Status::Ok;
}

SurfaceTarget::Status SurfaceTarget::present(const Slot& slot) {
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &slot.drawn;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain_;
    info.pImageIndices = &slot.index;
    const VkResult result = gpu_.vk.QueuePresentKHR(gpu_.queue, &info);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        outOfDate_ = true;
        return Status::OutOfDate;
    }
    vkCheck(result, "vkQueuePresentKHR");
    return Status::Ok;
}

}  // namespace lp

#pragma once

#define VK_NO_PROTOTYPES
#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

namespace lp {

// Vulkan is loaded at run time, so a device without it gets a clear message instead of an app that will not
// start, and so that newer entry points can be optional.

#define LP_VK_GLOBAL(X) X(CreateInstance) X(EnumerateInstanceExtensionProperties) X(EnumerateInstanceLayerProperties)

#define LP_VK_INSTANCE(X)                                                                              \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties)                      \
    X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceMemoryProperties)                     \
    X(EnumerateDeviceExtensionProperties) X(CreateDevice) X(GetDeviceProcAddr)

#define LP_VK_INSTANCE_OPTIONAL(X)                                                                     \
    X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR)                                         \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR)                   \
    X(GetPhysicalDeviceSurfacePresentModesKHR) X(CreateHeadlessSurfaceEXT)                             \
    X(CreateDebugUtilsMessengerEXT) X(DestroyDebugUtilsMessengerEXT)

#ifdef __ANDROID__
#define LP_VK_PLATFORM(X) X(CreateAndroidSurfaceKHR)
#else
#define LP_VK_PLATFORM(X)
#endif

#define LP_VK_DEVICE(X)                                                                                \
    X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueSubmit)                                \
    X(AllocateMemory) X(FreeMemory) X(MapMemory)                                                       \
    X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory)                \
    X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory)                    \
    X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler)                          \
    X(CreateShaderModule) X(DestroyShaderModule) X(CreatePipelineCache) X(DestroyPipelineCache)        \
    X(GetPipelineCacheData) X(CreateGraphicsPipelines) X(DestroyPipeline)                              \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateDescriptorSetLayout)                      \
    X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool)                     \
    X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets)                           \
    X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer)                \
    X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers)           \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass)                \
    X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw)          \
    X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdClearColorImage)        \
    X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences)                                     \
    X(CreateSemaphore) X(DestroySemaphore)                                                             \
    X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults)

#define LP_VK_DEVICE_OPTIONAL(X)                                                                       \
    X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR)       \
    X(QueuePresentKHR) X(SetHdrMetadataEXT)

/// Entry points without their "vk" prefix. Optional ones may be null.
struct VkApi {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
#define X(name) PFN_vk##name name = nullptr;
    LP_VK_GLOBAL(X)
    LP_VK_INSTANCE(X)
    LP_VK_INSTANCE_OPTIONAL(X)
    LP_VK_PLATFORM(X)
    LP_VK_DEVICE(X)
    LP_VK_DEVICE_OPTIONAL(X)
#undef X

    /// Each returns false if something it needs is missing.
    bool loadLibrary();
    bool loadInstance(VkInstance instance);
    bool loadDevice(VkDevice device);
};

const char* toString(VkResult result);

}  // namespace lp

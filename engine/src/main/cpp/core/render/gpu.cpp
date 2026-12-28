#include "core/render/gpu.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "core/base/checked_file.h"
#include "core/base/log.h"

namespace lp {
namespace {

constexpr const char* kTag = "Gpu";

template <class Enumerate>
auto enumerate(Enumerate call) {
    // The set can change between the two calls, in which case the driver says so and we ask again.
    for (;;) {
        uint32_t count = 0;
        vkCheck(call(&count, nullptr), "enumerate");
        using Item = std::remove_pointer_t<typename Enumerate::Pointer>;
        std::vector<Item> items(count);
        const VkResult result = call(&count, items.data());
        if (result == VK_INCOMPLETE) continue;
        vkCheck(result, "enumerate");
        items.resize(count);
        return items;
    }
}

/// Wraps a lambda together with the element type it fills in, which a generic lambda cannot express.
template <class Item, class F>
struct Enumerator {
    using Pointer = Item*;
    F f;
    VkResult operator()(uint32_t* count, Item* items) const { return f(count, items); }
};
template <class Item, class F>
Enumerator<Item, F> enumerator(F f) {
    return {std::move(f)};
}

bool contains(const std::vector<VkExtensionProperties>& list, const char* name) {
    return std::any_of(list.begin(), list.end(), [&](const auto& e) { return std::strcmp(e.extensionName, name) == 0; });
}

}  // namespace

std::atomic<int> Gpu::validationErrors_{0};

Gpu::Gpu(const Options& options) : pipelineCachePath_(options.pipelineCachePath) {
    try {
        if (!vk.loadLibrary()) throw GpuError(VK_ERROR_INCOMPATIBLE_DRIVER, "Vulkan is not available");
        createInstance(options);
        createDevice(options);
        if (options.onDevice) options.onDevice(*this);
        createPipelineCache();
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vkCheck(vk.CreateSampler(device, &sampler, nullptr, &nearestSampler), "vkCreateSampler");
    } catch (...) {
        destroy();
        throw;
    }
}

Gpu::~Gpu() {
    vk.DeviceWaitIdle(device);
    savePipelineCache();
    destroy();
}

void Gpu::destroy() {
    if (device) {
        if (nearestSampler) vk.DestroySampler(device, nearestSampler, nullptr);
        if (pipelineCache) vk.DestroyPipelineCache(device, pipelineCache, nullptr);
        if (vk.DestroyDevice) vk.DestroyDevice(device, nullptr);
    }
    if (messenger_) vk.DestroyDebugUtilsMessengerEXT(instance, messenger_, nullptr);
    if (instance && vk.DestroyInstance) vk.DestroyInstance(instance, nullptr);
    device = VK_NULL_HANDLE;
    instance = VK_NULL_HANDLE;
}

VkBool32 Gpu::onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                        const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        validationErrors_.fetch_add(1);
        LP_LOGE("VkValidation", "%s", data->pMessage);
    }
    return VK_FALSE;
}

void Gpu::createInstance(const Options& options) {
    const auto available = enumerate(enumerator<VkExtensionProperties>([&](uint32_t* n, VkExtensionProperties* p) {
        return vk.EnumerateInstanceExtensionProperties(nullptr, n, p);
    }));
    std::vector<const char*> extensions;
    if (options.presentation) {
        extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef __ANDROID__
        extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#else
        extensions.push_back(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME);
#endif
        for (const char* name : extensions) {
            if (!contains(available, name)) throw GpuError(VK_ERROR_EXTENSION_NOT_PRESENT, name);
        }
        hasColorSpaces = contains(available, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
        if (hasColorSpaces) extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    }

    std::vector<const char*> layers;
    bool debugUtils = false;
    if (options.validation) {
        constexpr const char* kLayer = "VK_LAYER_KHRONOS_validation";
        const auto present = enumerate(enumerator<VkLayerProperties>(
            [&](uint32_t* n, VkLayerProperties* p) { return vk.EnumerateInstanceLayerProperties(n, p); }));
        if (std::any_of(present.begin(), present.end(), [&](const auto& l) { return std::strcmp(l.layerName, kLayer) == 0; })) {
            layers.push_back(kLayer);
            const auto fromLayer = enumerate(enumerator<VkExtensionProperties>([&](uint32_t* n, VkExtensionProperties* p) {
                return vk.EnumerateInstanceExtensionProperties(kLayer, n, p);
            }));
            debugUtils = contains(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) ||
                         contains(fromLayer, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            if (debugUtils) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        } else {
            LP_LOGW(kTag, "Validation was requested but the layer is not installed");
        }
    }

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "LumaPort";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount = static_cast<uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    vkCheck(vk.CreateInstance(&info, nullptr, &instance), "vkCreateInstance");
    if (!vk.loadInstance(instance)) throw GpuError(VK_ERROR_INCOMPATIBLE_DRIVER, "incomplete Vulkan instance");

    if (debugUtils && vk.CreateDebugUtilsMessengerEXT) {
        VkDebugUtilsMessengerCreateInfoEXT messenger{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messenger.pfnUserCallback = &Gpu::onMessage;
        vkCheck(vk.CreateDebugUtilsMessengerEXT(instance, &messenger, nullptr, &messenger_), "vkCreateDebugUtilsMessengerEXT");
    }
}

void Gpu::createDevice(const Options& options) {
    const auto devices = enumerate(enumerator<VkPhysicalDevice>(
        [&](uint32_t* n, VkPhysicalDevice* p) { return vk.EnumeratePhysicalDevices(instance, n, p); }));
    bool found = false;
    uint32_t timestampBits = 0;
    for (VkPhysicalDevice candidate : devices) {
        uint32_t count = 0;
        vk.GetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vk.GetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
        for (uint32_t i = 0; i < count && !found; ++i) {
            if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            found = true;
            physicalDevice = candidate;
            queueFamily = i;
            timestampBits = families[i].timestampValidBits;
        }
        if (found) break;
    }
    if (!found) throw GpuError(VK_ERROR_INCOMPATIBLE_DRIVER, "no Vulkan device can draw");
    vk.GetPhysicalDeviceProperties(physicalDevice, &properties);
    hasTimestamps = timestampBits > 0 && properties.limits.timestampPeriod > 0;

    const auto available = enumerate(enumerator<VkExtensionProperties>([&](uint32_t* n, VkExtensionProperties* p) {
        return vk.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, n, p);
    }));
    std::vector<const char*> extensions;
    if (options.presentation) {
        if (!contains(available, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            throw GpuError(VK_ERROR_EXTENSION_NOT_PRESENT, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        }
        extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        hasHdrMetadata = contains(available, VK_EXT_HDR_METADATA_EXTENSION_NAME);
        if (hasHdrMetadata) extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    }

    const float priority = 1;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkPhysicalDeviceFeatures features{};  // Nothing beyond the core guarantees is needed.
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.pEnabledFeatures = &features;
    vkCheck(vk.CreateDevice(physicalDevice, &info, nullptr, &device), "vkCreateDevice");
    if (!vk.loadDevice(device)) throw GpuError(VK_ERROR_INCOMPATIBLE_DRIVER, "incomplete Vulkan device");
    vk.GetDeviceQueue(device, queueFamily, 0, &queue);
    LP_LOGI(kTag, "%s, Vulkan %u.%u.%u", properties.deviceName, VK_API_VERSION_MAJOR(properties.apiVersion),
            VK_API_VERSION_MINOR(properties.apiVersion), VK_API_VERSION_PATCH(properties.apiVersion));
}

void Gpu::createPipelineCache() {
    std::vector<char> data;
    if (!pipelineCachePath_.empty()) data = loadChecked(pipelineCachePath_);
    // Drivers are supposed to reject a foreign cache, but not all do so gracefully, so check the header here:
    // length, version, vendor, device and the driver's own UUID.
    bool usable = data.size() >= sizeof(VkPipelineCacheHeaderVersionOne);
    if (usable) {
        VkPipelineCacheHeaderVersionOne header;
        std::memcpy(&header, data.data(), sizeof header);
        usable = header.headerSize == sizeof header && header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
                 header.vendorID == properties.vendorID && header.deviceID == properties.deviceID &&
                 std::memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE) == 0;
    }
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (usable) {
        info.initialDataSize = data.size();
        info.pInitialData = data.data();
    }
    VkResult result = vk.CreatePipelineCache(device, &info, nullptr, &pipelineCache);
    if (result < 0 && usable) {
        usable = false;
        info.initialDataSize = 0;
        info.pInitialData = nullptr;
        result = vk.CreatePipelineCache(device, &info, nullptr, &pipelineCache);
    }
    vkCheck(result, "vkCreatePipelineCache");
    if (usable) savedSize_ = pipelineCacheSize();
}

/// The most that could be had from the cache. It may turn out to be a little less.
std::size_t Gpu::pipelineCacheSize() const {
    std::size_t size = 0;
    return vk.GetPipelineCacheData(device, pipelineCache, &size, nullptr) == VK_SUCCESS ? size : 0;
}

void Gpu::savePipelineCache() {
    if (pipelineCachePath_.empty() || !pipelineCache) return;
    const std::size_t most = pipelineCacheSize();
    if (most == savedSize_) return;
    std::size_t size = most;
    std::vector<char> data(size);
    if (vk.GetPipelineCacheData(device, pipelineCache, &size, data.data()) != VK_SUCCESS) return;
    data.resize(size);
    // Every screen has a device of its own, and several may well come here at the same moment.
    if (saveChecked(pipelineCachePath_, data)) savedSize_ = most;
}

std::unique_ptr<Gpu> GpuPool::take() {
    {
        std::lock_guard lock(mutex_);
        ++inUse_;
        if (!spare_.empty()) {
            std::unique_ptr<Gpu> gpu = std::move(spare_.back());
            spare_.pop_back();
            return gpu;
        }
    }
    try {
        return std::make_unique<Gpu>(options_);
    } catch (...) {
        giveBack(nullptr, false);
        throw;
    }
}

void GpuPool::giveBack(std::unique_ptr<Gpu> gpu, bool usable) {
    std::lock_guard lock(mutex_);
    if (usable) spare_.push_back(std::move(gpu));
    // With none in use, nobody is drawing, and nobody can begin before this is done. After a failure, the spare ones
    // may be no better, or take up the memory that was missing.
    if (--inUse_ == 0 || !usable) spare_.clear();
}

std::size_t GpuPool::spare() const {
    std::lock_guard lock(mutex_);
    return spare_.size();
}

uint32_t Gpu::memoryType(uint32_t allowed, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) const {
    VkPhysicalDeviceMemoryProperties memory;
    vk.GetPhysicalDeviceMemoryProperties(physicalDevice, &memory);
    for (const VkMemoryPropertyFlags wanted : {required | preferred, required}) {
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if ((allowed >> i & 1) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
        }
    }
    throw GpuError(VK_ERROR_OUT_OF_DEVICE_MEMORY, "no suitable memory type");
}

// ---------------------------------------------------------------------------------------------------------

HostBuffer::HostBuffer(const Gpu& gpu, VkDeviceSize size, VkBufferUsageFlags usage, bool readBack)
    : gpu_(gpu), size_(size) {
    const VkApi& vk = gpu.vk;
    try {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = size;
        info.usage = usage;
        vkCheck(vk.CreateBuffer(gpu.device, &info, nullptr, &buffer_), "vkCreateBuffer");
        VkMemoryRequirements needs;
        vk.GetBufferMemoryRequirements(gpu.device, buffer_, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex =
            gpu.memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                           readBack ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0);
        vkCheck(vk.AllocateMemory(gpu.device, &allocation, nullptr, &memory_), "vkAllocateMemory");
        vkCheck(vk.BindBufferMemory(gpu.device, buffer_, memory_, 0), "vkBindBufferMemory");
        void* mapped = nullptr;
        vkCheck(vk.MapMemory(gpu.device, memory_, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        data_ = static_cast<uint8_t*>(mapped);
    } catch (...) {
        vk.DestroyBuffer(gpu.device, buffer_, nullptr);
        vk.FreeMemory(gpu.device, memory_, nullptr);
        throw;
    }
}

HostBuffer::~HostBuffer() {
    gpu_.vk.DestroyBuffer(gpu_.device, buffer_, nullptr);
    gpu_.vk.FreeMemory(gpu_.device, memory_, nullptr);  // Also unmaps.
}

GpuImage::GpuImage(const Gpu& gpu, VkFormat format, VkExtent2D extent, VkImageUsageFlags usage)
    : gpu_(gpu), format_(format), extent_(extent) {
    const VkApi& vk = gpu.vk;
    try {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, 1};
        info.mipLevels = 1;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        vkCheck(vk.CreateImage(gpu.device, &info, nullptr, &image_), "vkCreateImage");
        VkMemoryRequirements needs;
        vk.GetImageMemoryRequirements(gpu.device, image_, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex = gpu.memoryType(needs.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkCheck(vk.AllocateMemory(gpu.device, &allocation, nullptr, &memory_), "vkAllocateMemory");
        vkCheck(vk.BindImageMemory(gpu.device, image_, memory_, 0), "vkBindImageMemory");
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image_;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCheck(vk.CreateImageView(gpu.device, &view, nullptr, &view_), "vkCreateImageView");
    } catch (...) {
        vk.DestroyImage(gpu.device, image_, nullptr);
        vk.FreeMemory(gpu.device, memory_, nullptr);
        throw;
    }
}

GpuImage::~GpuImage() {
    gpu_.vk.DestroyImageView(gpu_.device, view_, nullptr);
    gpu_.vk.DestroyImage(gpu_.device, image_, nullptr);
    gpu_.vk.FreeMemory(gpu_.device, memory_, nullptr);
}

namespace {

struct UseState {
    VkImageLayout layout;
    VkPipelineStageFlags stage;
    VkAccessFlags access;
};

UseState stateOf(GpuImage::Use use) {
    switch (use) {
        case GpuImage::Use::Undefined: return {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0};
        case GpuImage::Use::CopyTarget:
            return {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
        case GpuImage::Use::CopySource:
            return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT};
        case GpuImage::Use::Sampled:
            return {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT};
        case GpuImage::Use::Attachment:
            return {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    }
    return {};
}

}  // namespace

void GpuImage::transition(VkCommandBuffer cmd, Use next, bool discard) {
    const UseState from = stateOf(use_), to = stateOf(next);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = from.access;
    barrier.dstAccessMask = to.access;
    barrier.oldLayout = discard ? VK_IMAGE_LAYOUT_UNDEFINED : from.layout;
    barrier.newLayout = to.layout;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image_;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    gpu_.vk.CmdPipelineBarrier(cmd, from.stage, to.stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    use_ = next;
}

bool ensureImage(const Gpu& gpu, std::unique_ptr<GpuImage>& image, VkFormat format, VkExtent2D extent,
                 VkImageUsageFlags usage) {
    if (image && image->format() == format && image->extent().width == extent.width &&
        image->extent().height == extent.height) {
        return false;
    }
    image.reset();  // Free the old one first: two 4K images at once is a lot to ask for no reason.
    image = std::make_unique<GpuImage>(gpu, format, extent, usage);
    return true;
}

}  // namespace lp

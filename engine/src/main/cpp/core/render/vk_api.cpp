#include "core/render/vk_api.h"

#include <dlfcn.h>

#include <initializer_list>

#include "core/base/log.h"

namespace lp {
namespace {
constexpr const char* kTag = "Vulkan";
}

bool VkApi::loadLibrary() {
    static void* library = [] {
        void* handle = nullptr;
        for (const char* name : {"libvulkan.so", "libvulkan.so.1"}) {
            if (!handle) handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        }
        return handle;  // Never closed: drivers do not all survive being unloaded.
    }();
    if (!library) {
        LP_LOGE(kTag, "No Vulkan loader on this device");
        return false;
    }
    GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
    if (!GetInstanceProcAddr) return false;
    bool complete = true;
#define X(name)                                                                                        \
    name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(VK_NULL_HANDLE, "vk" #name));            \
    complete = complete && name;
    LP_VK_GLOBAL(X)
#undef X
    return complete;
}

bool VkApi::loadInstance(VkInstance instance) {
    bool complete = true;
#define X(name)                                                                                        \
    name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(instance, "vk" #name));                  \
    if (!name) {                                                                                       \
        LP_LOGE(kTag, "Missing vk" #name);                                                             \
        complete = false;                                                                              \
    }
    LP_VK_INSTANCE(X)
#undef X
#define X(name) name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(instance, "vk" #name));
    LP_VK_INSTANCE_OPTIONAL(X)
    LP_VK_PLATFORM(X)
#undef X
    return complete;
}

bool VkApi::loadDevice(VkDevice device) {
    bool complete = true;
#define X(name)                                                                                        \
    name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name));                      \
    if (!name) {                                                                                       \
        LP_LOGE(kTag, "Missing vk" #name);                                                             \
        complete = false;                                                                              \
    }
    LP_VK_DEVICE(X)
#undef X
#define X(name) name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name));
    LP_VK_DEVICE_OPTIONAL(X)
#undef X
    return complete;
}

const char* toString(VkResult result) {
    switch (result) {
#define X(name) case name: return #name;
        X(VK_SUCCESS)
        X(VK_NOT_READY)
        X(VK_TIMEOUT)
        X(VK_INCOMPLETE)
        X(VK_SUBOPTIMAL_KHR)
        X(VK_ERROR_OUT_OF_HOST_MEMORY)
        X(VK_ERROR_OUT_OF_DEVICE_MEMORY)
        X(VK_ERROR_INITIALIZATION_FAILED)
        X(VK_ERROR_DEVICE_LOST)
        X(VK_ERROR_MEMORY_MAP_FAILED)
        X(VK_ERROR_LAYER_NOT_PRESENT)
        X(VK_ERROR_EXTENSION_NOT_PRESENT)
        X(VK_ERROR_FEATURE_NOT_PRESENT)
        X(VK_ERROR_INCOMPATIBLE_DRIVER)
        X(VK_ERROR_TOO_MANY_OBJECTS)
        X(VK_ERROR_FORMAT_NOT_SUPPORTED)
        X(VK_ERROR_SURFACE_LOST_KHR)
        X(VK_ERROR_NATIVE_WINDOW_IN_USE_KHR)
        X(VK_ERROR_OUT_OF_DATE_KHR)
#undef X
        default: return "VkResult(other)";
    }
}

}  // namespace lp

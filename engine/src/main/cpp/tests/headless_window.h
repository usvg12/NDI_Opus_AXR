#pragma once

#include <atomic>

#include "core/render/surface_target.h"

namespace lptest {

using namespace lp;

/// A window without a screen. Counts what is done to it, and can be told to fail.
class HeadlessWindow final : public PresentationWindow {
public:
    explicit HeadlessWindow(std::atomic<int>* alive = nullptr) : alive_(alive) {
        if (alive_) ++*alive_;
    }
    ~HeadlessWindow() override {
        if (alive_) --*alive_;
    }
    VkSurfaceKHR createSurface(const Gpu& gpu) override {
        ++creations;
        if (failures > 0) {
            --failures;
            throw GpuError(VK_ERROR_SURFACE_LOST_KHR, "headless window");
        }
        VkHeadlessSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        vkCheck(gpu.vk.CreateHeadlessSurfaceEXT(gpu.instance, &info, nullptr, &surface), "vkCreateHeadlessSurfaceEXT");
        return surface;
    }
    void setFrameRate(float hz) override { frameRate = hz; }

    std::atomic<int> creations{0};
    std::atomic<int> failures{0};
    std::atomic<float> frameRate{0};

private:
    std::atomic<int>* alive_;
};

}  // namespace lptest

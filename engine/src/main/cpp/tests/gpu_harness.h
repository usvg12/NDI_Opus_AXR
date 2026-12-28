#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/render/gpu.h"
#include "core/render/video_renderer.h"
#include "tests/testing.h"

namespace lptest {

using Pixel = std::array<double, 4>;

/// An off-screen picture read back from the GPU, components in 0..1.
struct Readback {
    int width = 0, height = 0;
    std::vector<Pixel> pixels;
    const Pixel& at(int x, int y) const { return pixels[static_cast<std::size_t>(y * width + x)]; }
};

/// Renders off screen, with validation, and hands back the result. Shared by all the tests in a binary because
/// creating a device is by far the slowest part.
class GpuHarness {
public:
    static GpuHarness& get();
    ~GpuHarness();
    GpuHarness(const GpuHarness&) = delete;
    GpuHarness& operator=(const GpuHarness&) = delete;

    lp::Gpu& gpu() { return *gpu_; }
    lp::VideoRenderer& renderer() { return *renderer_; }
    /// Starts the renderer afresh.
    void reset();

    struct Surface {
        int width = 0, height = 0;
        VkFormat format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        lp::SurfaceEncoding encoding = lp::SurfaceEncoding::Srgb;
    };
    Readback draw(const Surface& surface, const lp::PictureSettings& settings);
    Readback show(const lp::VideoFrame& frame, const Surface& surface, const lp::PictureSettings& settings) {
        renderer().upload(frame);
        return draw(surface, settings);
    }

private:
    GpuHarness();
    std::unique_ptr<lp::Gpu> gpu_;
    std::unique_ptr<lp::VideoRenderer> renderer_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
};

/// A frame that owns its pixels.
struct TestFrame {
    std::vector<uint8_t> bytes;
    lp::VideoFrame frame;

    /// Allocates a frame, optionally with padding after each row, and works out its planes.
    static TestFrame make(lp::PixelFormat pixel, int width, int height, int padding = 0,
                          lp::FieldMode field = lp::FieldMode::Progressive);
    /// Codes are in the format's own depth. Chroma is written at even x (and even y for 4:2:0).
    void setYcc(int x, int y, int luma, int cb, int cr);
    void setAlpha(int x, int y, int alpha);
    void setRgb(int x, int y, int r, int g, int b, int a);
    int luma(int x, int y) const;
};

}  // namespace lptest

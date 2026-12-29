#include "tests/gpu_harness.h"

#include <algorithm>
#include <cstring>

namespace lptest {

using namespace lp;

GpuHarness& GpuHarness::get() {
    static GpuHarness instance;
    return instance;
}

GpuHarness::GpuHarness() {
    Gpu::Options options;
    options.validation = true;
    options.presentation = false;
    try {
        gpu_ = std::make_unique<Gpu>(options);
    } catch (const GpuError& e) {
        SKIP(std::string("no usable Vulkan device: ") + e.what());
    }
    const VkApi& vk = gpu_->vk;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = gpu_->queueFamily;
    vkCheck(vk.CreateCommandPool(gpu_->device, &pool, nullptr, &pool_), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = pool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    vkCheck(vk.AllocateCommandBuffers(gpu_->device, &allocate, &cmd_), "vkAllocateCommandBuffers");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCheck(vk.CreateFence(gpu_->device, &fence, nullptr, &fence_), "vkCreateFence");
    reset();
}

GpuHarness::~GpuHarness() {
    renderer_.reset();
    gpu_->vk.DestroyFence(gpu_->device, fence_, nullptr);
    gpu_->vk.DestroyCommandPool(gpu_->device, pool_, nullptr);
}

void GpuHarness::reset() {
    renderer_.reset();
    renderer_ = std::make_unique<VideoRenderer>(*gpu_);
}

Readback GpuHarness::draw(const Surface& s, const PictureSettings& settings) {
    const VkApi& vk = gpu_->vk;
    const VkExtent2D extent{static_cast<uint32_t>(s.width), static_cast<uint32_t>(s.height)};
    const int bytes = s.format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
    GpuImage image(*gpu_, s.format, extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    HostBuffer buffer(*gpu_, static_cast<VkDeviceSize>(s.width) * extent.height * static_cast<VkDeviceSize>(bytes),
                      VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);

    vkCheck(vk.ResetCommandPool(gpu_->device, pool_, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vk.BeginCommandBuffer(cmd_, &begin), "vkBeginCommandBuffer");
    VideoRenderer::Target target;
    target.view = image.view();
    target.format = s.format;
    target.extent = extent;
    target.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    target.encoding = s.encoding;
    target.bits = s.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 10 : 8;
    renderer_->record(cmd_, target, settings);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent.width, extent.height, 1};
    vk.CmdCopyImageToBuffer(cmd_, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.handle(), 1, &region);
    VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vk.CmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
    vkCheck(vk.EndCommandBuffer(cmd_), "vkEndCommandBuffer");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd_;
    vkCheck(vk.QueueSubmit(gpu_->queue, 1, &submit, fence_), "vkQueueSubmit");
    vkCheck(vk.WaitForFences(gpu_->device, 1, &fence_, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    vkCheck(vk.ResetFences(gpu_->device, 1, &fence_), "vkResetFences");

    Readback result;
    result.width = s.width;
    result.height = s.height;
    result.pixels.resize(static_cast<std::size_t>(s.width) * extent.height);
    for (std::size_t i = 0; i < result.pixels.size(); ++i) {
        uint32_t v;
        std::memcpy(&v, buffer.data() + i * static_cast<std::size_t>(bytes), 4);
        if (s.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
            result.pixels[i] = {(v & 1023) / 1023.0, (v >> 10 & 1023) / 1023.0, (v >> 20 & 1023) / 1023.0, (v >> 30) / 3.0};
        } else {
            result.pixels[i] = {(v & 255) / 255.0, (v >> 8 & 255) / 255.0, (v >> 16 & 255) / 255.0, (v >> 24) / 255.0};
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------

TestFrame TestFrame::make(PixelFormat pixel, int width, int height, int padding, FieldMode field) {
    TestFrame t;
    t.frame.format = {pixel, width, height, tightStride(pixel, (width + 1) / 2 * 2) + padding, field};
    const auto planes = describePlanes(t.frame.format);
    REQUIRE(planes.has_value());
    t.frame.planes = *planes;
    std::size_t size = 0;
    for (int i = 0; i < planes->count; ++i) {
        const PlaneLayout& p = planes->plane[static_cast<std::size_t>(i)];
        size = std::max(size, p.offset + p.sizeBytes());
    }
    t.bytes.assign(size, 0xCD);  // Exactly as large as promised, so a sanitizer sees any overrun.
    t.frame.data = t.bytes.data();
    return t;
}

void TestFrame::setYcc(int x, int y, int luma, int cb, int cr) {
    const auto at = [&](int plane, int px, int py, int bytesPer) {
        const PlaneLayout& p = frame.planes.plane[static_cast<std::size_t>(plane)];
        return bytes.data() + p.offset + p.strideBytes * static_cast<std::size_t>(py) + static_cast<std::size_t>(px * bytesPer);
    };
    const auto put8 = [](uint8_t* p, int v) { *p = static_cast<uint8_t>(v); };
    const auto put16 = [](uint8_t* p, int v) {
        const auto s = static_cast<uint16_t>(v);
        std::memcpy(p, &s, 2);
    };
    const bool evenX = (x & 1) == 0, evenY = (y & 1) == 0;
    switch (frame.format.pixel) {
        case PixelFormat::UYVY:
        case PixelFormat::UYVA:
            put8(at(0, x, y, 2) + 1, luma);
            if (evenX) put8(at(0, x, y, 2), cb), put8(at(0, x, y, 2) + 2, cr);
            break;
        case PixelFormat::P216:
        case PixelFormat::PA16:
            put16(at(0, x, y, 2), luma);
            if (evenX) put16(at(1, x, y, 2), cb), put16(at(1, x, y, 2) + 2, cr);
            break;
        case PixelFormat::NV12:
            put8(at(0, x, y, 1), luma);
            if (evenX && evenY) put8(at(1, x, y / 2, 1), cb), put8(at(1, x, y / 2, 1) + 1, cr);
            break;
        case PixelFormat::I420:
        case PixelFormat::YV12:
            put8(at(0, x, y, 1), luma);
            if (evenX && evenY) put8(at(1, x / 2, y / 2, 1), cb), put8(at(2, x / 2, y / 2, 1), cr);
            break;
        case PixelFormat::NA48:
        case PixelFormat::NB48:
            put8(at(0, x, y, 1), luma), put8(at(1, x, y, 1), cb), put8(at(2, x, y, 1), cr);
            break;
        case PixelFormat::NA4G:
        case PixelFormat::NB4G:
            put16(at(0, x, y, 2), luma), put16(at(1, x, y, 2), cb), put16(at(2, x, y, 2), cr);
            break;
        default: REQUIRE(false);
    }
}

void TestFrame::setAlpha(int x, int y, int alpha) {
    const bool wide = frame.format.bitDepth() == 16;
    const PlaneLayout& p = frame.planes.plane[static_cast<std::size_t>(frame.planes.count - 1)];
    uint8_t* at = bytes.data() + p.offset + p.strideBytes * static_cast<std::size_t>(y) + static_cast<std::size_t>(x * (wide ? 2 : 1));
    if (wide) {
        const auto v = static_cast<uint16_t>(alpha);
        std::memcpy(at, &v, 2);
    } else {
        *at = static_cast<uint8_t>(alpha);
    }
}

void TestFrame::setRgb(int x, int y, int r, int g, int b, int a) {
    const PlaneLayout& p = frame.planes.plane[0];
    uint8_t* at = bytes.data() + p.offset + p.strideBytes * static_cast<std::size_t>(y) + static_cast<std::size_t>(x * 4);
    const bool bgr = frame.format.pixel == PixelFormat::BGRA || frame.format.pixel == PixelFormat::BGRX;
    at[0] = static_cast<uint8_t>(bgr ? b : r);
    at[1] = static_cast<uint8_t>(g);
    at[2] = static_cast<uint8_t>(bgr ? r : b);
    at[3] = static_cast<uint8_t>(a);
}

int TestFrame::luma(int x, int y) const {
    const PlaneLayout& p = frame.planes.plane[0];
    const uint8_t* row = bytes.data() + p.offset + p.strideBytes * static_cast<std::size_t>(y);
    if (frame.format.bitDepth() == 16) {
        uint16_t v;
        std::memcpy(&v, row + x * 2, 2);
        return v;
    }
    return frame.format.pixel == PixelFormat::UYVY || frame.format.pixel == PixelFormat::UYVA ? row[x * 2 + 1] : row[x];
}

}  // namespace lptest

#include "core/render/video_renderer.h"

#include <algorithm>
#include <cstring>

namespace lp {
namespace {

constexpr uint32_t kFullscreenVert[] =
#include "fullscreen.vert.inc"
    ;
constexpr uint32_t kUnpackFrag[] =
#include "unpack.frag.inc"
    ;
constexpr uint32_t kDeinterlaceFrag[] =
#include "deinterlace.frag.inc"
    ;
constexpr uint32_t kScaleFrag[] =
#include "scale.frag.inc"
    ;

constexpr int kSampledBindings = 4;
constexpr int kMaxDraws = 12;
constexpr int64_t kMaxPixels = 8192 * 8192;  // Twice 8K. Anything larger is a mistake or an attack.
constexpr VkDeviceSize kRowAlignment = 256;  // The most any implementation may prefer for buffer-to-image copies.

VkFormat formatOf(PlaneTexel texel) {
    switch (texel) {
        case PlaneTexel::R8: return VK_FORMAT_R8_UINT;
        case PlaneTexel::RG8: return VK_FORMAT_R8G8_UINT;
        case PlaneTexel::RGBA8: return VK_FORMAT_R8G8B8A8_UINT;
        case PlaneTexel::R16: return VK_FORMAT_R16_UINT;
        case PlaneTexel::RG16: return VK_FORMAT_R16G16_UINT;
    }
    return VK_FORMAT_UNDEFINED;
}

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment) { return (value + alignment - 1) / alignment * alignment; }

VkShaderModule createShader(const Gpu& gpu, const uint32_t* code, std::size_t bytes) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule shader = VK_NULL_HANDLE;
    vkCheck(gpu.vk.CreateShaderModule(gpu.device, &info, nullptr, &shader), "vkCreateShaderModule");
    return shader;
}

}  // namespace

VideoRenderer::VideoRenderer(const Gpu& gpu) : VideoRenderer(gpu, Empty{}) {
    const VkApi& vk = gpu.vk;
    std::array<VkDescriptorSetLayoutBinding, kSampledBindings + 1> bindings{};
    for (uint32_t i = 0; i <= kSampledBindings; ++i) {
        const bool uniform = i == kSampledBindings;
        bindings[i].binding = i;
        bindings[i].descriptorType = uniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = static_cast<uint32_t>(bindings.size());
    set.pBindings = bindings.data();
    vkCheck(vk.CreateDescriptorSetLayout(gpu.device, &set, nullptr, &setLayout_), "vkCreateDescriptorSetLayout");

    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &setLayout_;
    vkCheck(vk.CreatePipelineLayout(gpu.device, &layout, nullptr, &pipelineLayout_), "vkCreatePipelineLayout");

    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxDraws * kSampledBindings},
                                          {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMaxDraws}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = kMaxDraws;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    vkCheck(vk.CreateDescriptorPool(gpu.device, &pool, nullptr, &descriptorPool_), "vkCreateDescriptorPool");

    vertexShader_ = createShader(gpu, kFullscreenVert, sizeof kFullscreenVert);
    fragmentShaders_[static_cast<std::size_t>(Shader::Unpack)] = createShader(gpu, kUnpackFrag, sizeof kUnpackFrag);
    fragmentShaders_[static_cast<std::size_t>(Shader::Deinterlace)] = createShader(gpu, kDeinterlaceFrag, sizeof kDeinterlaceFrag);
    fragmentShaders_[static_cast<std::size_t>(Shader::Scale)] = createShader(gpu, kScaleFrag, sizeof kScaleFrag);

    uniformStride_ = alignUp(sizeof(PassParams), std::max<VkDeviceSize>(1, gpu.properties.limits.minUniformBufferOffsetAlignment));
    uniforms_ = std::make_unique<HostBuffer>(gpu, uniformStride_ * kMaxDraws, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
}

VideoRenderer::~VideoRenderer() {
    const VkApi& vk = gpu_.vk;
    vk.DeviceWaitIdle(gpu_.device);
    for (VkFramebuffer f : framebuffers_) vk.DestroyFramebuffer(gpu_.device, f, nullptr);
    for (auto& [key, p] : pipelines_) vk.DestroyPipeline(gpu_.device, p, nullptr);
    for (auto& [key, r] : renderPasses_) vk.DestroyRenderPass(gpu_.device, r, nullptr);
    for (VkShaderModule s : fragmentShaders_) vk.DestroyShaderModule(gpu_.device, s, nullptr);
    vk.DestroyShaderModule(gpu_.device, vertexShader_, nullptr);
    vk.DestroyDescriptorPool(gpu_.device, descriptorPool_, nullptr);
    vk.DestroyPipelineLayout(gpu_.device, pipelineLayout_, nullptr);
    vk.DestroyDescriptorSetLayout(gpu_.device, setLayout_, nullptr);
}

void VideoRenderer::clear() {
    hasPicture_ = false;
    pending_.clear();
    stagingUsed_ = 0;
    fieldHistory_ = 0;
    // Hundreds of megabytes for a large picture, and the next one may be small or a long time coming.
    staging_.reset();
    for (auto& image : planeImages_) image.reset();
    for (auto& image : pictures_) image.reset();
    progressive_.reset();
    halfScaled_.reset();
}

// ---------------------------------------------------------------------------------------------------------
// Upload

bool VideoRenderer::upload(const VideoFrame& frame) {
    const auto limit = static_cast<int>(gpu_.properties.limits.maxImageDimension2D);
    if (frame.format.width > limit || frame.format.pictureHeight() > limit ||
        static_cast<int64_t>(frame.format.width) * frame.format.pictureHeight() > kMaxPixels) {
        return false;
    }
    // Anything still pending has been superseded, except that interlaced video needs every field.
    if (!frame.format.isField() && frame.format.field != FieldMode::Interleaved) {
        pending_.clear();
        stagingUsed_ = 0;
    }
    if (frame.format.field == FieldMode::Interleaved && frame.format.height >= 4) {
        stageField(frame, FieldMode::Field0, true);
        stageField(frame, FieldMode::Field1, true);
    } else {
        stageField(frame, frame.format.field, false);
    }
    hasPicture_ = true;
    return true;
}

void VideoRenderer::stageField(const VideoFrame& frame, FieldMode field, bool everyOtherLine) {
    VideoFormat format = frame.format;
    FramePlanes planes = frame.planes;
    format.field = field;
    if (everyOtherLine) {
        format.height /= 2;
        for (int i = 0; i < planes.count; ++i) planes.plane[static_cast<std::size_t>(i)].height /= 2;
    }
    const auto sameShape = [](const VideoFormat& a, const VideoFormat& b) {
        return a.pixel == b.pixel && a.width == b.width && a.height == b.height && a.isField() == b.isField();
    };
    if (!sameShape(format, format_) || pending_.size() >= 4) {
        pending_.clear();
        stagingUsed_ = 0;
        fieldHistory_ = 0;
    }

    PendingUpload upload;
    upload.field = field;
    VkDeviceSize needed = stagingUsed_;
    std::array<VkDeviceSize, FramePlanes::kMax> strides{};
    for (int i = 0; i < planes.count; ++i) {
        const auto n = static_cast<std::size_t>(i);
        const auto texel = static_cast<VkDeviceSize>(bytesPerTexel(planes.plane[n].texel));
        strides[n] = alignUp(static_cast<VkDeviceSize>(planes.plane[n].width) * texel, kRowAlignment);
        upload.offsets[n] = needed;
        upload.rowTexels[n] = static_cast<uint32_t>(strides[n] / texel);
        needed += strides[n] * static_cast<VkDeviceSize>(planes.plane[n].height);
    }
    if (!staging_ || staging_->size() < needed) {
        // Room for several fields, so that a burst of them does not reallocate each time.
        const VkDeviceSize one = needed - stagingUsed_;
        auto larger = std::make_unique<HostBuffer>(gpu_, format.isField() ? std::max(needed, one * 4) : needed,
                                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        if (stagingUsed_ > 0) std::memcpy(larger->data(), staging_->data(), stagingUsed_);
        staging_ = std::move(larger);
    }

    std::vector<ParallelCopier::Job> jobs;
    for (int i = 0; i < planes.count; ++i) {
        const auto n = static_cast<std::size_t>(i);
        const PlaneLayout& p = planes.plane[n];
        ParallelCopier::Job job;
        job.to = staging_->data() + upload.offsets[n];
        job.toStride = strides[n];
        job.from = frame.data + p.offset + (everyOtherLine && field == FieldMode::Field1 ? p.strideBytes : 0);
        job.fromStride = p.strideBytes * (everyOtherLine ? 2 : 1);
        job.rowBytes = static_cast<std::size_t>(p.width) * static_cast<std::size_t>(bytesPerTexel(p.texel));
        job.rows = static_cast<std::size_t>(p.height);
        jobs.push_back(job);
    }
    copier_.copy(jobs);

    stagingUsed_ = needed;
    format_ = format;
    planes_ = planes;
    color_ = frame.color;
    pending_.push_back(upload);
}

void VideoRenderer::copyToPlanes(VkCommandBuffer cmd, const PendingUpload& upload) {
    for (int i = 0; i < planes_.count; ++i) {
        const auto n = static_cast<std::size_t>(i);
        const PlaneLayout& p = planes_.plane[n];
        const VkExtent2D extent{static_cast<uint32_t>(p.width), static_cast<uint32_t>(p.height)};
        ensureImage(gpu_, planeImages_[n], formatOf(p.texel), extent, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        planeImages_[n]->transition(cmd, GpuImage::Use::CopyTarget, true);
        VkBufferImageCopy region{};
        region.bufferOffset = upload.offsets[n];
        region.bufferRowLength = upload.rowTexels[n];
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {extent.width, extent.height, 1};
        gpu_.vk.CmdCopyBufferToImage(cmd, staging_->handle(), planeImages_[n]->handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        planeImages_[n]->transition(cmd, GpuImage::Use::Sampled);
    }
}

// ---------------------------------------------------------------------------------------------------------
// Drawing

void VideoRenderer::beginRecording() {
    for (VkFramebuffer f : framebuffers_) gpu_.vk.DestroyFramebuffer(gpu_.device, f, nullptr);
    framebuffers_.clear();
    vkCheck(gpu_.vk.ResetDescriptorPool(gpu_.device, descriptorPool_, 0), "vkResetDescriptorPool");
    uniformsUsed_ = 0;
    passCount_ = 0;
    horizontal_.staging.reset();
    vertical_.staging.reset();
}

VideoRenderer::Attachment VideoRenderer::intermediate(const GpuImage& image) {
    return {image.view(), image.format(), image.extent(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
}

VideoRenderer::Grid VideoRenderer::eyeGrid(const VideoFormat& format, StereoLayout layout) {
    return {layout == StereoLayout::SideBySide && format.width >= 4 ? 2 : 1,
            layout == StereoLayout::TopBottom && format.pictureHeight() >= 4 ? 2 : 1};
}

void VideoRenderer::recordBlank(VkCommandBuffer cmd, const Target& target) {
    beginRecording();
    const Attachment surface{target.view, target.format, target.extent, target.finalLayout};
    const VkRenderPass pass = renderPass(target.format, target.finalLayout, true);
    VkClearValue clear{};
    clear.color.float32[3] = target.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 1.0f : 0.0f;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass;
    begin.framebuffer = framebuffer(pass, surface);
    begin.renderArea.extent = target.extent;
    begin.clearValueCount = 1;
    begin.pClearValues = &clear;
    gpu_.vk.CmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    gpu_.vk.CmdEndRenderPass(cmd);
}

void VideoRenderer::record(VkCommandBuffer cmd, const Target& target, const PictureSettings& settings) {
    beginRecording();
    const Attachment surface{target.view, target.format, target.extent, target.finalLayout};
    ColorPlan plan = planColor(format_, color_, settings, target.encoding, target.bits);
    PassParams& params = plan.params;

    const int width = format_.width, height = format_.height;
    const int pictureHeight = format_.pictureHeight();
    const bool interlaced = format_.isField();
    const auto [columns, rows] = eyeGrid(format_, settings.layout);
    params.picture[0] = width;
    params.picture[1] = height;
    params.picture[2] = columns == 2 ? width / 2 : 0;
    if (settings.swapEyes) {
        params.field[2] = columns == 2 ? width / 2 / 2 * 2 : 0;  // Even, to keep chroma pairs together.
        params.field[3] = rows == 2 ? height / 2 : 0;
    }
    ++drawCounter_;
    params.dither[1] = static_cast<float>(drawCounter_ % 61) * 5.588238f;
    params.dither[2] = static_cast<float>(drawCounter_ % 53) * 7.310313f;

    // A single eye is the same picture, drawn on a target that ends where that eye does.
    const int outWidth = static_cast<int>(target.extent.width) * (settings.singleEye ? columns : 1);
    const int outHeight = static_cast<int>(target.extent.height) * (settings.singleEye ? rows : 1);
    const bool scaleX = outWidth != width, scaleY = outHeight != pictureHeight;
    const bool shrinking = outWidth < width || outHeight < pictureHeight;
    // Averaging several source pixels into one is only right in linear light. Enlarging looks better without:
    // it keeps ringing even between dark and bright edges. HDR signals are perceptual by design: leave them.
    const bool linear = shrinking && !plan.hasAlpha() && !isHdr(target.encoding);
    // Half floats where the extra precision or range means something; ten bits otherwise, at half the bandwidth.
    const VkFormat working = plan.hasAlpha() || plan.sixteenBit ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    constexpr VkImageUsageFlags kWorkingUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const VkExtent2D sourceExtent{static_cast<uint32_t>(width), static_cast<uint32_t>(height)};

    GpuImage* picture = nullptr;
    if (interlaced) {
        // Each new field becomes the newest entry of a ring. On a redraw the newest is unpacked again in place.
        const std::size_t count = std::max<std::size_t>(1, pending_.size());
        for (std::size_t i = 0; i < count; ++i) {
            if (!pending_.empty()) {
                const FieldMode field = pending_[i].field;
                copyToPlanes(cmd, pending_[i]);
                fieldHistory_ = field != newestField_ ? std::min(fieldHistory_ + 1, 3) : 0;
                newestField_ = field;
                fieldIndex_ = (fieldIndex_ + 1) % 4;
            }
            auto& slot = pictures_[static_cast<std::size_t>(fieldIndex_)];
            ensureImage(gpu_, slot, working, sourceExtent, kWorkingUsage);
            unpack(cmd, plan, params, intermediate(*slot), false);
        }
        params.field[0] = newestField_ == FieldMode::Field1 ? 1 : 0;
        params.field[1] = settings.deinterlace ? fieldHistory_ : 0;

        std::vector<GpuImage*> fields;
        for (int age = 0; age < 4; ++age) {
            GpuImage* image = pictures_[static_cast<std::size_t>((fieldIndex_ + 4 - age) % 4)].get();
            // Fields that do not exist yet are never read, but every binding has to refer to something.
            const bool usable = image && image->format() == working && image->extent().width == sourceExtent.width &&
                                image->extent().height == sourceExtent.height && image->lastUse() != GpuImage::Use::Undefined;
            if (!usable) params.field[1] = std::min(params.field[1], age - 1);
            fields.push_back(usable ? image : fields.front());
        }
        const bool last = !scaleX && !scaleY;
        Attachment to = surface;
        if (!last) {
            const VkExtent2D full{sourceExtent.width, static_cast<uint32_t>(pictureHeight)};
            ensureImage(gpu_, progressive_, working, full, kWorkingUsage);
            picture = progressive_.get();
            to = intermediate(*picture);
        }
        draw(cmd, Shader::Deinterlace, {last}, params, fields, to);
        if (last) picture = nullptr;
    } else {
        if (!pending_.empty()) copyToPlanes(cmd, pending_.back());
        newestField_ = FieldMode::Progressive;
        const bool last = !scaleX && !scaleY;
        if (last) {
            unpack(cmd, plan, params, surface, true);
        } else {
            ensureImage(gpu_, pictures_[0], working, sourceExtent, kWorkingUsage);
            picture = pictures_[0].get();
            unpack(cmd, plan, params, intermediate(*picture), false);
        }
    }
    pending_.clear();
    stagingUsed_ = 0;

    if (!picture) return;
    if (scaleX) {
        prepareAxis(cmd, horizontal_, width, outWidth, columns, settings.sharpness);
        Attachment to = surface;
        if (scaleY) {
            const VkFormat format = linear ? VK_FORMAT_R16G16B16A16_SFLOAT : working;
            ensureImage(gpu_, halfScaled_, format, {target.extent.width, static_cast<uint32_t>(pictureHeight)}, kWorkingUsage);
            to = intermediate(*halfScaled_);
        }
        draw(cmd, Shader::Scale, {horizontal_.taps, false, linear, linear && !scaleY, !scaleY}, params, {picture, horizontal_.table.get()}, to);
        picture = halfScaled_.get();
    }
    if (scaleY) {
        prepareAxis(cmd, vertical_, pictureHeight, outHeight, rows, settings.sharpness);
        draw(cmd, Shader::Scale, {vertical_.taps, true, linear && !scaleX, linear, true}, params, {picture, vertical_.table.get()}, surface);
    }
}

void VideoRenderer::unpack(VkCommandBuffer cmd, const ColorPlan& plan, const PassParams& params, const Attachment& to, bool final) {
    std::vector<GpuImage*> inputs;
    for (int i = 0; i < planes_.count; ++i) inputs.push_back(planeImages_[static_cast<std::size_t>(i)].get());
    draw(cmd, Shader::Unpack,
         {static_cast<int32_t>(plan.layout), static_cast<int32_t>(plan.alpha), static_cast<int32_t>(plan.tone), plan.key, final, plan.sixteenBit},
         params, inputs, to);
}

void VideoRenderer::prepareAxis(VkCommandBuffer cmd, Axis& axis, int in, int out, int eyes, float sharpness) {
    if (axis.table && axis.in == in && axis.out == out && axis.eyes == eyes && axis.sharpness == sharpness) return;
    const AxisPlan plan = planAxis(in, out, eyes, sharpness);
    const VkExtent2D extent{static_cast<uint32_t>(out), static_cast<uint32_t>(plan.rows())};
    const VkDeviceSize bytes = plan.texels.size() * sizeof(float);
    axis.staging = std::make_unique<HostBuffer>(gpu_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    std::memcpy(axis.staging->data(), plan.texels.data(), bytes);
    ensureImage(gpu_, axis.table, VK_FORMAT_R32G32B32A32_SFLOAT, extent, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    axis.table->transition(cmd, GpuImage::Use::CopyTarget, true);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent.width, extent.height, 1};
    gpu_.vk.CmdCopyBufferToImage(cmd, axis.staging->handle(), axis.table->handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    axis.table->transition(cmd, GpuImage::Use::Sampled);
    axis.in = in;
    axis.out = out;
    axis.eyes = eyes;
    axis.sharpness = sharpness;
    axis.taps = plan.taps;
}

void VideoRenderer::draw(VkCommandBuffer cmd, Shader shader, const std::array<int32_t, 6>& constants, const PassParams& params,
                         const std::vector<GpuImage*>& inputs, const Attachment& to) {
    const VkApi& vk = gpu_.vk;
    if (uniformsUsed_ >= kMaxDraws) throw GpuError(VK_ERROR_TOO_MANY_OBJECTS, "too many passes in one frame");

    // Inputs come first so that their barriers are recorded outside the render pass.
    for (GpuImage* image : inputs) {
        if (image->lastUse() != GpuImage::Use::Sampled) image->transition(cmd, GpuImage::Use::Sampled);
    }
    for (auto* image : {pictures_[0].get(), pictures_[1].get(), pictures_[2].get(), pictures_[3].get(), progressive_.get(), halfScaled_.get()}) {
        if (image && image->view() == to.view) image->transition(cmd, GpuImage::Use::Attachment, true);
    }

    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = descriptorPool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &setLayout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    vkCheck(vk.AllocateDescriptorSets(gpu_.device, &allocate, &set), "vkAllocateDescriptorSets");

    std::array<VkDescriptorImageInfo, kSampledBindings> images{};
    std::array<VkWriteDescriptorSet, kSampledBindings + 1> writes{};
    for (uint32_t i = 0; i < kSampledBindings; ++i) {
        // A shader counts as using every binding it mentions, even in branches its constants switch off. So
        // give the spare ones something valid too.
        const GpuImage& image = *inputs[std::min<std::size_t>(i, inputs.size() - 1)];
        images[i] = {gpu_.nearestSampler, image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    const VkDeviceSize offset = uniformStride_ * static_cast<VkDeviceSize>(uniformsUsed_++);
    std::memcpy(uniforms_->data() + offset, &params, sizeof params);
    const VkDescriptorBufferInfo uniform{uniforms_->handle(), offset, sizeof(PassParams)};
    writes[kSampledBindings] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[kSampledBindings].dstSet = set;
    writes[kSampledBindings].dstBinding = kSampledBindings;
    writes[kSampledBindings].descriptorCount = 1;
    writes[kSampledBindings].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[kSampledBindings].pBufferInfo = &uniform;
    vk.UpdateDescriptorSets(gpu_.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

    const VkRenderPass pass = renderPass(to.format, to.finalLayout);
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass;
    begin.framebuffer = framebuffer(pass, to);
    begin.renderArea.extent = to.extent;
    const VkPipeline program = pipeline({shader, constants, pass});
    vk.CmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program);
    vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &set, 0, nullptr);
    const VkViewport viewport{0, 0, static_cast<float>(to.extent.width), static_cast<float>(to.extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, to.extent};
    vk.CmdSetViewport(cmd, 0, 1, &viewport);
    vk.CmdSetScissor(cmd, 0, 1, &scissor);
    vk.CmdDraw(cmd, 3, 1, 0, 0);
    vk.CmdEndRenderPass(cmd);
    ++passCount_;
}

VkFramebuffer VideoRenderer::framebuffer(VkRenderPass pass, const Attachment& to) {
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = pass;
    info.attachmentCount = 1;
    info.pAttachments = &to.view;
    info.width = to.extent.width;
    info.height = to.extent.height;
    info.layers = 1;
    framebuffers_.push_back(VK_NULL_HANDLE);
    vkCheck(gpu_.vk.CreateFramebuffer(gpu_.device, &info, nullptr, &framebuffers_.back()), "vkCreateFramebuffer");
    return framebuffers_.back();
}

VkRenderPass VideoRenderer::renderPass(VkFormat format, VkImageLayout finalLayout, bool clear) {
    VkRenderPass& pass = renderPasses_[{format, finalLayout, clear}];
    if (pass) return pass;
    const bool external = finalLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentDescription attachment{};
    attachment.format = format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    // Normally every pixel is about to be drawn, so what was there before does not matter.
    attachment.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = external ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.finalLayout = finalLayout;
    const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    // For a surface: wait for the image to have been acquired before touching its layout, and make the result
    // visible to whoever reads it next.
    std::array<VkSubpassDependency, 2> dependencies{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].srcStageMask = dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &attachment;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = external ? 2 : 0;
    info.pDependencies = dependencies.data();
    vkCheck(gpu_.vk.CreateRenderPass(gpu_.device, &info, nullptr, &pass), "vkCreateRenderPass");
    return pass;
}

VkPipeline VideoRenderer::pipeline(const PipelineKey& key) {
    VkPipeline& result = pipelines_[key];
    if (result) return result;

    std::array<VkSpecializationMapEntry, 6> entries{};
    for (uint32_t i = 0; i < entries.size(); ++i) entries[i] = {i, i * 4, 4};
    const VkSpecializationInfo special{static_cast<uint32_t>(entries.size()), entries.data(), sizeof key.constants, key.constants.data()};
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertexShader_;
    stages[0].pName = "main";
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragmentShaders_[static_cast<std::size_t>(key.shader)];
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = &special;

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = static_cast<uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = pipelineLayout_;
    info.renderPass = key.renderPass;
    vkCheck(gpu_.vk.CreateGraphicsPipelines(gpu_.device, gpu_.pipelineCache, 1, &info, nullptr, &result), "vkCreateGraphicsPipelines");
    return result;
}

}  // namespace lp

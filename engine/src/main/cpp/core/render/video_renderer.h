#pragma once

#include <array>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

#include "core/base/parallel_copy.h"
#include "core/render/color_plan.h"
#include "core/render/gpu.h"
#include "core/render/scaler.h"
#include "core/video/video_frame.h"

namespace lp {

/// Draws video frames: uploads the sender's samples and runs the shader passes that turn them into a picture.
///
/// Usage per frame: upload() any new frames, record(), submit the command buffer, and wait for it to finish
/// before the next upload(). Only one submission may be in flight, which is also what keeps latency down.
class VideoRenderer {
public:
    explicit VideoRenderer(const Gpu& gpu);
    ~VideoRenderer();
    VideoRenderer(const VideoRenderer&) = delete;
    VideoRenderer& operator=(const VideoRenderer&) = delete;

    struct Target {
        VkImageView view = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkExtent2D extent{};
        VkImageLayout finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        SurfaceEncoding encoding = SurfaceEncoding::Srgb;
        int bits = 8;  ///< Per colour component, for exact rounding.
    };

    /// Copies the frame's samples. The frame itself is no longer needed afterwards. Returns false, and changes
    /// nothing, if the frame is larger than the GPU can handle.
    bool upload(const VideoFrame& frame);
    /// Records everything needed to show the most recent frame.
    void record(VkCommandBuffer cmd, const Target& target, const PictureSettings& settings);
    /// Records an empty picture: black, or fully transparent if the surface has alpha.
    void recordBlank(VkCommandBuffer cmd, const Target& target);

    bool hasPicture() const { return hasPicture_; }
    /// Forgets the current picture and any history, and gives back the memory they took.
    void clear();

    struct Grid {
        int columns = 1, rows = 1;
    };
    /// How the eyes are packed into a frame.
    static Grid eyeGrid(const VideoFormat& format, StereoLayout layout);

    // About the most recent frame.
    const VideoFormat& format() const { return format_; }
    const ColorDescription& color() const { return color_; }

    /// Passes run by the last record(), for tests and diagnostics.
    int lastPassCount() const { return passCount_; }
    /// How many different pipelines have been needed so far.
    std::size_t pipelineCount() const { return pipelines_.size(); }

private:
    /// Makes nothing yet. From there on the destructor clears up whatever there is, however far the rest gets.
    struct Empty {};
    VideoRenderer(const Gpu& gpu, Empty) : gpu_(gpu), copier_(2) {}

    enum class Shader : uint8_t { Unpack, Deinterlace, Scale };

    struct PendingUpload {
        VkDeviceSize offsets[FramePlanes::kMax] = {};
        uint32_t rowTexels[FramePlanes::kMax] = {};
        FieldMode field = FieldMode::Progressive;
    };

    struct PipelineKey {
        Shader shader;
        std::array<int32_t, 6> constants;
        VkRenderPass renderPass;
        auto operator<=>(const PipelineKey&) const = default;
    };

    struct Axis {
        int in = 0, out = 0, eyes = 0;
        float sharpness = -1;
        int taps = 0;
        std::unique_ptr<GpuImage> table;
        std::unique_ptr<HostBuffer> staging;  ///< Kept until the copy has certainly run.
    };

    struct Attachment {
        VkImageView view;
        VkFormat format;
        VkExtent2D extent;
        VkImageLayout finalLayout;
    };

    void beginRecording();
    void stageField(const VideoFrame& frame, FieldMode field, bool everyOtherLine);
    void copyToPlanes(VkCommandBuffer cmd, const PendingUpload& upload);
    void unpack(VkCommandBuffer cmd, const ColorPlan& plan, const PassParams& params, const Attachment& to, bool final);
    void draw(VkCommandBuffer cmd, Shader shader, const std::array<int32_t, 6>& constants, const PassParams& params,
              const std::vector<GpuImage*>& inputs, const Attachment& to);
    void prepareAxis(VkCommandBuffer cmd, Axis& axis, int in, int out, int eyes, float sharpness);
    static Attachment intermediate(const GpuImage& image);

    VkRenderPass renderPass(VkFormat format, VkImageLayout finalLayout, bool clear = false);
    VkFramebuffer framebuffer(VkRenderPass pass, const Attachment& to);
    VkPipeline pipeline(const PipelineKey& key);

    const Gpu& gpu_;
    ParallelCopier copier_;

    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkShaderModule vertexShader_ = VK_NULL_HANDLE;
    std::array<VkShaderModule, 3> fragmentShaders_{};
    std::map<std::tuple<VkFormat, VkImageLayout, bool>, VkRenderPass> renderPasses_;
    std::map<PipelineKey, VkPipeline> pipelines_;

    std::unique_ptr<HostBuffer> uniforms_;
    VkDeviceSize uniformStride_ = 0;
    int uniformsUsed_ = 0;
    std::vector<VkFramebuffer> framebuffers_;  ///< Made for one recording and destroyed at the next.

    std::unique_ptr<HostBuffer> staging_;
    VkDeviceSize stagingUsed_ = 0;
    std::vector<PendingUpload> pending_;

    bool hasPicture_ = false;
    VideoFormat format_;
    FramePlanes planes_;       ///< Of one field, for interlaced video.
    ColorDescription color_;
    FieldMode newestField_ = FieldMode::Progressive;
    std::array<std::unique_ptr<GpuImage>, FramePlanes::kMax> planeImages_;

    /// The unpacked picture; for interlaced video the last four fields, newest at fieldIndex_.
    std::array<std::unique_ptr<GpuImage>, 4> pictures_;
    int fieldIndex_ = 0;
    int fieldHistory_ = 0;     ///< Earlier fields that are valid and of alternating parity.
    std::unique_ptr<GpuImage> progressive_;
    std::unique_ptr<GpuImage> halfScaled_;
    Axis horizontal_, vertical_;

    uint32_t drawCounter_ = 0;
    int passCount_ = 0;
};

}  // namespace lp

#include "core/render/render_loop.h"

#include <algorithm>
#include <chrono>
#include <new>
#include <utility>

#include "core/base/clock.h"
#include "core/base/log.h"

namespace lp {
namespace {

constexpr const char* kTag = "Render";
constexpr int64_t kEarlyNs = 300'000;              // Close enough to due; waiting again would cost more.
constexpr std::size_t kMaxQueued = 8;              // Only smooth playback queues at all.
constexpr std::size_t kFieldHistory = 4;           // What the de-interlacer can make use of.
constexpr uint64_t kAcquireTimeoutNs = 100 * kNsPerMs;
constexpr uint64_t kGpuTimeoutNs = 2 * kNsPerSec;  // Far beyond any real frame: the GPU has hung.
constexpr int64_t kFailureWindowNs = 30 * kNsPerSec;
constexpr int kMaxFailures = 8;

using SteadyTime = std::chrono::steady_clock::time_point;
SteadyTime steadyTime(int64_t ns) { return SteadyTime(std::chrono::duration_cast<SteadyTime::duration>(std::chrono::nanoseconds(ns))); }

}  // namespace

RenderLoop::RenderLoop(Config config) : config_(std::move(config)) {
    worker_.start("lp-render", ThreadRole::Display, [this] { run(); });
}

RenderLoop::~RenderLoop() {
    worker_.requestStop();
    {
        std::lock_guard lock(mutex_);  // So that the wake-up cannot fall between its check and its wait.
    }
    wake_.notify_all();
    worker_.stop();
}

// ---------------------------------------------------------------------------------------------------------
// Called from any thread

void RenderLoop::setWindow(std::shared_ptr<PresentationWindow> window) {
    std::unique_lock lock(mutex_);
    nextWindow_ = std::move(window);
    const uint64_t ticket = ++windowTicket_;
    retryAtNs_ = 0;
    wake_.notify_all();
    const bool done = adopted_.wait_for(lock, std::chrono::seconds(4), [&] { return adoptedTicket_ >= ticket || worker_.stopping(); });
    if (!done) LP_LOGE(kTag, "The render thread is stuck; the old window may still be in use");
}

void RenderLoop::setOptions(const RenderOptions& options) {
    changeOptions([&](RenderOptions& o) { o = options; });
}

void RenderLoop::changeOptions(const std::function<void(RenderOptions&)>& change) {
    {
        std::lock_guard lock(mutex_);
        RenderOptions changed = options_;
        change(changed);
        if (changed == options_) return;
        options_ = changed;
        dirty_ = true;
    }
    wake_.notify_all();
}

RenderOptions RenderLoop::options() const {
    std::lock_guard lock(mutex_);
    return options_;
}

void RenderLoop::setViewSize(EyeSize view) {
    {
        std::lock_guard lock(mutex_);
        if (view == view_) return;
        view_ = view;
        dirty_ = true;
    }
    wake_.notify_all();
}

/// Drops the frames nobody will see. Returns how many of them would have been worth showing.
std::size_t RenderLoop::trimInbox(std::vector<Queued>& discarded) {
    // Fields are special: the de-interlacer wants the ones before the last as well.
    const bool field = !inbox_.empty() && inbox_.back().frame.format.isField();
    std::size_t keep = field ? kFieldHistory : 1;
    // Smooth playback queues frames until their moment comes, unless there is nowhere to show them.
    const bool allTimed = std::all_of(inbox_.begin(), inbox_.end(), [](const Queued& q) { return q.dueNs != 0; });
    if (allTimed && nextWindow_) keep = kMaxQueued;
    std::size_t dropped = 0;
    while (inbox_.size() > keep) {
        dropped += !field;
        discarded.push_back(std::move(inbox_.front()));
        inbox_.pop_front();
    }
    return dropped;
}

void RenderLoop::submit(VideoFrame frame, int64_t dueNs) {
    std::vector<Queued> discarded;  // Freed after the lock is released: returning a frame can take a while.
    std::size_t dropped = 0;
    {
        std::lock_guard lock(mutex_);
        inbox_.push_back({std::move(frame), dueNs});
        dropped = trimInbox(discarded);
    }
    wake_.notify_all();
    if (dropped > 0) {
        std::lock_guard lock(statsMutex_);
        stats_.superseded += static_cast<int64_t>(dropped);
    }
}

void RenderLoop::clear() {
    std::deque<Queued> discarded;
    {
        std::lock_guard lock(mutex_);
        discarded.swap(inbox_);
        clear_ = true;
    }
    wake_.notify_all();
}

void RenderLoop::releasePending() {
    std::deque<Queued> discarded;
    std::lock_guard lock(mutex_);
    discarded.swap(inbox_);
}

RenderStats RenderLoop::stats() const {
    RenderStats result;
    {
        std::lock_guard lock(statsMutex_);
        result = stats_;
    }
    result.shownPerSecond = shownRate_.perSecond(nowNs());
    result.latencyMs = latency_.summarize();
    result.uploadMs = upload_.summarize();
    result.gpuMs = gpuTime_.summarize();
    return result;
}

// ---------------------------------------------------------------------------------------------------------
// The render thread

void RenderLoop::run() {
    while (!worker_.stopping()) {
        try {
            step();
        } catch (const GpuError& e) {
            recover(e.what(), e.surfaceLost());
        } catch (const std::bad_alloc&) {
            recover("out of memory", false);
        }
    }
    destroyGpu();
    std::lock_guard lock(mutex_);
    window_.reset();
    nextWindow_.reset();
    adopted_.notify_all();
}

void RenderLoop::waitForWork(std::unique_lock<std::mutex>& lock) {
    for (;;) {
        if (worker_.stopping() || windowTicket_ != adoptedTicket_) return;
        const int64_t now = nowNs();
        int64_t until = 0;  // 0: until something changes.
        const auto consider = [&](int64_t when) { until = until == 0 ? when : std::min(until, when); };
        if (window_) {
            bool ready = dirty_ || clear_;
            if (!inbox_.empty()) {
                if (inbox_.front().dueNs <= now + kEarlyNs) ready = true;
                else consider(inbox_.front().dueNs - kEarlyNs / 2);
            }
            if (const int64_t settles = sizer_.pendingUntilNs()) {
                if (settles <= now) ready = true;
                else consider(settles);
            }
            if (retryAtNs_ > now) {
                ready = false;
                until = retryAtNs_;
            }
            if (ready) return;
        }
        if (until == 0) wake_.wait(lock);
        else wake_.wait_until(lock, steadyTime(until));
    }
}

void RenderLoop::adoptWindow(std::unique_lock<std::mutex>& lock) {
    const uint64_t ticket = windowTicket_;
    std::shared_ptr<PresentationWindow> next = nextWindow_;
    lock.unlock();
    target_.reset();
    window_.reset();  // The last reference to the old one, so that it is gone before anyone is told it is.
    lock.lock();
    window_ = std::move(next);
    adoptedTicket_ = ticket;
    dirty_ = true;
    failures_ = 0;
    conservative_ = false;
    hintedRate_ = 0;
    adopted_.notify_all();
    std::lock_guard statsLock(statsMutex_);
    stats_.failed = false;
}

void RenderLoop::step() {
    std::vector<Queued> due, discarded;
    RenderOptions options;
    EyeSize view;
    bool dirty = false, clearNow = false;
    std::size_t dropped = 0;
    {
        std::unique_lock lock(mutex_);
        waitForWork(lock);
        if (worker_.stopping()) return;
        if (windowTicket_ != adoptedTicket_) {
            adoptWindow(lock);
            return;
        }
        dirty = std::exchange(dirty_, false);
        clearNow = std::exchange(clear_, false);
        options = options_;
        view = view_;
        const int64_t now = nowNs();
        while (!inbox_.empty() && inbox_.front().dueNs <= now + kEarlyNs) {
            due.push_back(std::move(inbox_.front()));
            inbox_.pop_front();
        }
        if (!due.empty()) {
            const std::size_t keep = due.back().frame.format.isField() ? kFieldHistory : 1;
            while (due.size() > keep) {
                dropped += keep == 1;
                discarded.push_back(std::move(due.front()));
                due.erase(due.begin());
            }
        }
    }
    discarded.clear();
    if (dropped > 0) {
        std::lock_guard lock(statsMutex_);
        stats_.superseded += static_cast<int64_t>(dropped);
    }

    const int64_t workStart = nowNs();
    if (!gpu_) createGpu();
    if (clearNow) {
        renderer_->clear();
        hasNewFrame_ = false;
        blank_ = true;
        dirty = true;
    }
    if (!due.empty()) {
        const int64_t start = nowNs();
        for (Queued& q : due) {
            if (!renderer_->upload(q.frame)) {
                LP_LOGW(kTag, "Ignoring a %dx%d frame: too large for this GPU", q.frame.format.width, q.frame.format.height);
                continue;
            }
            newest_ = {q.frame.sequence, q.frame.arrivalNs, q.dueNs, q.frame.intervalNs(), q.frame.steady ? q.frame.rate.hz() : 0};
            hasNewFrame_ = true;
            blank_ = false;
            q.frame = {};  // Hand the memory back to the NDI runtime as early as possible.
        }
        upload_.add(nsToMs(nowNs() - start));
    }

    // Only now that the frame is safe with the renderer: this can fail, and the sender may not send another.
    if (!target_) {
        target_ = std::make_unique<SurfaceTarget>(*gpu_, window_);
        sizer_.restart();
        dirty = true;
    }

    EyeSize size;  // Of the whole surface.
    if (renderer_->hasPicture()) {
        const VideoFormat& format = renderer_->format();
        const auto [columns, rows] = VideoRenderer::eyeGrid(format, options.picture.layout);
        const int across = options.picture.singleEye ? 1 : columns, down = options.picture.singleEye ? 1 : rows;
        const EyeSize eye = sizer_.update({format.width / columns, format.pictureHeight() / rows}, view, across, down, nowNs(), options.picture.exactSize);
        size = {eye.width * across, eye.height * down};
        const auto rate = static_cast<float>(newest_.hz * (format.isField() ? 2 : 1));
        if (rate != hintedRate_) {
            hintedRate_ = rate;
            window_->setFrameRate(rate);
        }
    } else if (!blank_) {
        return;
    }
    const bool resized = !blank_ && !(size == drawnSize_);
    if (!hasNewFrame_ && !dirty && !resized) return;

    if (!draw(options, size, blank_, workStart)) {
        // No buffer to draw into just now, or it was not accepted. Keep the picture and come back shortly.
        std::lock_guard lock(mutex_);
        dirty_ = true;
        retryAtNs_ = nowNs() + 10 * kNsPerMs;
        return;
    }
    drawnSize_ = size;
    std::lock_guard lock(mutex_);
    retryAtNs_ = 0;
}

SurfaceTarget::Wish RenderLoop::wishFor(const RenderOptions& options, EyeSize size) const {
    SurfaceTarget::Wish wish;
    wish.extent = {static_cast<uint32_t>(size.width), static_cast<uint32_t>(size.height)};
    const ColorDescription color = effectiveColor(renderer_->color(), options.picture);
    wish.alpha = !options.picture.opaque && ((renderer_->format().hasAlpha() && options.picture.useAlpha) || options.picture.key);
    wish.primaries = color.primaries;
    wish.transfer = options.allowHdr ? color.transfer : Transfer::Sdr;
    wish.peakNits = options.picture.hdrPeakNits;
    if (conservative_) {
        wish.primaries = Primaries::Bt709;
        wish.transfer = Transfer::Sdr;
        const double shrink = std::min(1.0, 4096.0 / std::max(size.width, size.height));
        wish.extent.width = static_cast<uint32_t>(size.width * shrink);
        wish.extent.height = static_cast<uint32_t>(size.height * shrink);
    }
    return wish;
}

bool RenderLoop::draw(const RenderOptions& options, EyeSize size, bool blank, int64_t workStartNs) {
    const VkApi& vk = gpu_->vk;
    SurfaceTarget::Wish wish;
    if (blank) wish.extent = {64, 64};
    else wish = wishFor(options, size);

    SurfaceTarget::Slot slot;
    auto status = SurfaceTarget::Status::OutOfDate;
    for (int attempt = 0; attempt < 3 && status == SurfaceTarget::Status::OutOfDate; ++attempt) {
        try {
            target_->configure(wish);
        } catch (const GpuError&) {
            // Perhaps the driver promised more than it can do. Ask for less next time.
            conservative_ = true;
            throw;
        }
        status = target_->acquire(kAcquireTimeoutNs, slot);
    }
    if (status != SurfaceTarget::Status::Ok) return false;

    vkCheck(vk.ResetCommandPool(gpu_->device, commandPool_, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vk.BeginCommandBuffer(commands_, &begin), "vkBeginCommandBuffer");
    if (queries_) {
        vk.CmdResetQueryPool(commands_, queries_, 0, 2);
        vk.CmdWriteTimestamp(commands_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries_, 0);
    }
    VideoRenderer::Target target;
    target.view = slot.view;
    target.format = target_->format();
    target.extent = target_->extent();
    target.encoding = target_->encoding();
    target.bits = target_->bits();
    if (blank) renderer_->recordBlank(commands_, target);
    else renderer_->record(commands_, target, options.picture);
    if (queries_) vk.CmdWriteTimestamp(commands_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries_, 1);
    vkCheck(vk.EndCommandBuffer(commands_), "vkEndCommandBuffer");

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &slot.acquired;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands_;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &slot.drawn;
    // Here rather than after the wait below, because an error in presenting skips that.
    vkCheck(vk.ResetFences(gpu_->device, 1, &finished_), "vkResetFences");
    vkCheck(vk.QueueSubmit(gpu_->queue, 1, &submit, finished_), "vkQueueSubmit");
    const bool accepted = target_->present(slot) == SurfaceTarget::Status::Ok;
    const int64_t presented = nowNs();

    // The next frame could not start before this one is done in any case, and waiting here gives an honest
    // measurement.
    const VkResult waited = vk.WaitForFences(gpu_->device, 1, &finished_, VK_TRUE, kGpuTimeoutNs);
    if (waited == VK_TIMEOUT) throw GpuError(VK_ERROR_DEVICE_LOST, "the GPU stopped responding");
    vkCheck(waited, "vkWaitForFences");
    if (!accepted) return false;
    const int64_t finished = nowNs();

    if (queries_) {
        uint64_t ticks[2] = {};
        if (vk.GetQueryPoolResults(gpu_->device, queries_, 0, 2, sizeof ticks, ticks, sizeof ticks[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ticks[1] > ticks[0]) {
            gpuTime_.add(static_cast<double>(ticks[1] - ticks[0]) * static_cast<double>(gpu_->properties.limits.timestampPeriod) / 1e6);
        }
    }
    const bool isNew = std::exchange(hasNewFrame_, false);
    if (isNew) {
        shownRate_.tick(presented);
        latency_.add(nsToMs(finished - std::max(newest_.arrivalNs, newest_.dueNs)));
    }
    {
        std::lock_guard lock(statsMutex_);
        stats_.shown += isNew;
        stats_.width = blank ? 0 : static_cast<int>(target.extent.width);
        stats_.height = blank ? 0 : static_cast<int>(target.extent.height);
        stats_.bits = target.bits;
        stats_.encoding = target.encoding;
        stats_.mailbox = target_->isMailbox();
    }
    if (config_.onWork && newest_.intervalNs > 0) config_.onWork(finished - workStartNs, newest_.intervalNs);
    if (isNew && config_.onShown) config_.onShown({newest_.sequence, newest_.arrivalNs, newest_.dueNs, presented, finished});
    if (const std::size_t pipelines = renderer_->pipelineCount(); pipelines != savedPipelines_) {
        // Compiling them took far longer than this does, and nobody is told before an app is killed in the background.
        gpu_->savePipelineCache();
        savedPipelines_ = pipelines;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------
// Setting up, and starting over

void RenderLoop::createGpu() {
    Gpu::Options options;
    options.pipelineCachePath = config_.pipelineCachePath;
    options.validation = config_.validation;
    gpu_ = std::make_unique<Gpu>(options);
    if (config_.onGpuCreated) config_.onGpuCreated(*gpu_);
    const VkApi& vk = gpu_->vk;
    OutputSizer::Limits limits;
    limits.maxWidth = limits.maxHeight = static_cast<int>(gpu_->properties.limits.maxImageDimension2D);
    sizer_.setLimits(limits);

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = gpu_->queueFamily;
    vkCheck(vk.CreateCommandPool(gpu_->device, &pool, nullptr, &commandPool_), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = commandPool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    vkCheck(vk.AllocateCommandBuffers(gpu_->device, &allocate, &commands_), "vkAllocateCommandBuffers");
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCheck(vk.CreateFence(gpu_->device, &fence, nullptr, &finished_), "vkCreateFence");
    if (gpu_->hasTimestamps) {
        VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        query.queryType = VK_QUERY_TYPE_TIMESTAMP;
        query.queryCount = 2;
        vkCheck(vk.CreateQueryPool(gpu_->device, &query, nullptr, &queries_), "vkCreateQueryPool");
    }
    renderer_ = std::make_unique<VideoRenderer>(*gpu_);
    savedPipelines_ = 0;
    hasNewFrame_ = false;
    std::lock_guard lock(statsMutex_);
    stats_.device = gpu_->properties.deviceName;
}

void RenderLoop::destroyGpu() {
    if (!gpu_) return;
    const VkApi& vk = gpu_->vk;
    vk.DeviceWaitIdle(gpu_->device);
    target_.reset();
    renderer_.reset();
    vk.DestroyQueryPool(gpu_->device, queries_, nullptr);
    vk.DestroyFence(gpu_->device, finished_, nullptr);
    vk.DestroyCommandPool(gpu_->device, commandPool_, nullptr);
    queries_ = VK_NULL_HANDLE;
    finished_ = VK_NULL_HANDLE;
    commandPool_ = VK_NULL_HANDLE;
    commands_ = VK_NULL_HANDLE;
    gpu_.reset();
}

void RenderLoop::recover(const std::string& message, bool surfaceOnly) {
    LP_LOGE(kTag, "%s; rebuilding %s", message.c_str(), surfaceOnly ? "the surface" : "everything");
    if (surfaceOnly) target_.reset();
    else destroyGpu();

    const int64_t now = nowNs();
    if (now - firstFailureNs_ > kFailureWindowNs) failures_ = 0;
    if (failures_++ == 0) firstFailureNs_ = now;
    const bool giveUp = failures_ > kMaxFailures;
    {
        std::lock_guard lock(mutex_);
        dirty_ = true;
        if (giveUp) window_.reset();  // Nothing happens without a window, until someone provides another.
        else retryAtNs_ = now + std::min<int64_t>(20 * kNsPerMs << failures_, kNsPerSec);
    }
    std::lock_guard lock(statsMutex_);
    ++stats_.recoveries;
    stats_.lastError = message;
    stats_.failed = giveUp;
}

}  // namespace lp

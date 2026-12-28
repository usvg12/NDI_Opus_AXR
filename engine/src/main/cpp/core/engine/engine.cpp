#include "core/engine/engine.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

#include "core/base/json.h"
#include "core/base/log.h"

namespace lp {
namespace {
constexpr const char* kTag = "Engine";
}

std::shared_ptr<Engine> Engine::create(Config config) { return std::shared_ptr<Engine>(new Engine(std::move(config))); }

Engine::Engine(Config config)
    : config_(std::move(config)),
      gpus_(std::make_shared<GpuPool>(Gpu::Options{config_.cacheDir.empty() ? "" : config_.cacheDir + "/pipelines.bin", config_.validation})) {}

Engine::~Engine() {
    shutDown();
    finder_.reset();
}

void Engine::shutDown() {
    std::lock_guard lock(mutex_);
    shutDown_ = true;
    changed_.notify_all();
}

void Engine::announce() {
    std::lock_guard lock(mutex_);
    ++version_;
    changed_.notify_all();
}

std::shared_ptr<NdiRuntime> Engine::runtime() const {
    std::lock_guard lock(mutex_);
    return loaded_.runtime;
}

std::string Engine::locate(const std::string& name) const {
    std::lock_guard lock(mutex_);
    for (const NdiSource& s : sources_) {
        if (s.name == name) return s.url;
    }
    return "";
}

std::vector<std::shared_ptr<Viewer>> Engine::viewers() const {
    std::lock_guard lock(mutex_);
    return viewersLocked();
}

// Do not let go of the result while holding the lock: it may be the last to hold on to a viewer, whose end is news.
std::vector<std::shared_ptr<Viewer>> Engine::viewersLocked() const {
    std::vector<std::shared_ptr<Viewer>> alive;
    for (const auto& weak : viewers_) {
        if (auto viewer = weak.lock()) alive.push_back(std::move(viewer));
    }
    return alive;
}

void Engine::startFinder() {
    const auto current = runtime();
    if (!current || !discovering_) return;
    Finder::Options options;
    options.showLocalSources = network_.showLocalSources;
    options.groups = normalizeGroupList(network_.ndi.groups);
    options.extraIps = normalizeHostList(network_.ndi.extraIps);
    finder_ = std::make_unique<Finder>(current, options, [this](const std::vector<NdiSource>& found) {
        {
            std::lock_guard lock(mutex_);
            sources_ = found;
        }
        announce();
    });
}

NdiRuntime::LoadStatus Engine::start(const std::vector<std::string>& candidates, const Network& network) {
    std::lock_guard admin(adminMutex_);
    // The runtime reads its settings once, when it is initialised. So everything that uses it has to let go
    // before it can be started again with new ones. A viewer that turns up in the meantime waits from the start.
    std::vector<std::shared_ptr<Viewer>> before, after;
    {
        std::lock_guard lock(mutex_);
        runtimePending_ = true;
        before = viewersLocked();
        for (const auto& viewer : before) viewer->player().hold();
    }
    for (const auto& viewer : before) viewer->player().settle();
    finder_.reset();
    std::weak_ptr<NdiRuntime> old;
    {
        std::lock_guard lock(mutex_);
        old = loaded_.runtime;
        loaded_ = {};
        sources_.clear();
        discoveryServers_ = normalizeHostList(network.ndi.discoveryServers);
    }
    // A frame on its way to the GPU may keep it alive a moment longer.
    for (int i = 0; i < 200 && !old.expired(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!old.expired()) LP_LOGE(kTag, "The previous NDI runtime is still in use");

    network_ = network;
    if (!config_.filesDir.empty() && !installNdiConfig(config_.filesDir, network.ndi)) {
        LP_LOGE(kTag, "Could not write the NDI configuration");
    }
    NdiRuntime::LoadResult result = NdiRuntime::load(candidates);
    LP_LOGI(kTag, "NDI runtime: %s %s", toString(result.status), result.runtime ? result.runtime->version().c_str() : result.detail.c_str());
    const auto status = result.status;
    {
        std::lock_guard lock(mutex_);
        loaded_ = std::move(result);
        attempted_ = true;
    }
    startFinder();
    {
        std::lock_guard lock(mutex_);
        runtimePending_ = false;
        after = viewersLocked();
        for (const auto& viewer : after) viewer->player().release();
    }
    announce();
    return status;
}

void Engine::setDiscovering(bool discovering) {
    std::lock_guard admin(adminMutex_);
    discovering_ = discovering;
    finder_.reset();
    if (discovering) startFinder();
}

std::shared_ptr<Viewer> Engine::createViewer() {
    // Viewers may outlive the engine by a moment while everything shuts down, so they only hold weak references.
    const std::weak_ptr<Engine> weak = weak_from_this();
    Player::Host host;
    host.receiverName = config_.receiverName;
    host.productVersion = config_.productVersion;
    host.runtime = [weak]() -> std::shared_ptr<NdiRuntime> {
        const auto engine = weak.lock();
        return engine ? engine->runtime() : nullptr;
    };
    host.locate = [weak](const std::string& name) {
        const auto engine = weak.lock();
        return engine ? engine->locate(name) : std::string();
    };
    host.discoveryServers = [weak]() -> std::string {
        const auto engine = weak.lock();
        if (!engine) return "";
        std::lock_guard lock(engine->mutex_);
        return engine->discoveryServers_;
    };
    host.changed = [weak] {
        if (const auto engine = weak.lock()) engine->announce();
    };
    RenderLoop::Config render;
    render.gpus = gpus_;
    render.onWork = config_.onRenderWork;

    int id;
    {
        std::lock_guard lock(mutex_);
        id = nextViewerId_++;
    }
    // Its disappearance is news too, whoever lets go of it last.
    const std::shared_ptr<Viewer> viewer(new Viewer(id, std::move(host), std::move(render), config_.audioRate), [weak](Viewer* v) {
        delete v;
        if (const auto engine = weak.lock()) engine->announce();
    });
    {
        std::lock_guard lock(mutex_);
        std::erase_if(viewers_, [](const auto& w) { return w.expired(); });
        viewers_.push_back(viewer);
        if (runtimePending_) viewer->player().hold();
    }
    announce();
    return viewer;
}

std::string Engine::waitForChange(uint64_t version, int timeoutMs) {
    uint64_t current;
    {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, std::chrono::milliseconds(std::max(0, timeoutMs)), [&] { return shutDown_ || version_ != version; });
        if (shutDown_ || version_ == version) return "";
        current = version_;
    }
    // Read after the version: if anything changes from here on, the next call returns at once.
    return describe(current);
}

std::string Engine::describe(uint64_t version) const {
    const auto active = viewers();
    JsonWriter json;
    json.beginObject().field("version", version);
    {
        std::lock_guard lock(mutex_);
        json.key("runtime").beginObject();
        json.field("status", attempted_ ? toString(loaded_.status) : "starting");
        json.field("version", loaded_.runtime ? loaded_.runtime->version() : std::string());
        json.field("path", loaded_.path).field("detail", loaded_.detail).endObject();
        json.key("sources").beginArray();
        for (const NdiSource& s : sources_) json.beginObject().field("name", s.name).field("url", s.url).endObject();
        json.endArray();
    }
    json.key("viewers").beginArray();
    for (const auto& viewer : active) viewer->describe(json);
    json.endArray().endObject();
    return json.str();
}

}  // namespace lp

#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/engine/viewer.h"
#include "core/ndi/finder.h"
#include "core/ndi/ndi_config.h"
#include "core/ndi/ndi_runtime.h"

namespace lp {

/// Everything that exists once: the NDI runtime, discovery, and the list of viewers.
///
/// All state the interface shows is read through one call, waitForChange(). Whoever calls it always gets the
/// complete, current picture, so an update can neither be lost nor arrive out of order.
class Engine : public std::enable_shared_from_this<Engine> {
public:
    struct Config {
        std::string filesDir;  ///< For the runtime's configuration file.
        std::string cacheDir;  ///< For compiled shaders.
        std::string receiverName = "LumaPort";
        std::string productVersion = "1.0";
        int audioRate = 48000;
        bool validation = false;
        std::function<void(int64_t workNs, int64_t budgetNs)> onRenderWork;
    };
    struct Network {
        NdiNetworkConfig ndi;
        bool showLocalSources = false;
        bool operator==(const Network&) const = default;
    };

    static std::shared_ptr<Engine> create(Config config);
    ~Engine();

    /// Loads the runtime from the first of `candidates` that works, and starts looking for sources. Call again
    /// to apply different settings or a different library: anything playing is interrupted and then resumed.
    /// Blocks for as long as that takes; safe to call from any thread.
    NdiRuntime::LoadStatus start(const std::vector<std::string>& candidates, const Network& network);

    /// Switches discovery off to save power, or on again. Switching it on always starts afresh, which is also
    /// the cure when the network has changed underneath it.
    void setDiscovering(bool discovering);

    std::shared_ptr<Viewer> createViewer();

    /// Waits until something has changed since `version` and returns everything as JSON, including the new
    /// version. Returns an empty string if nothing happens within `timeoutMs`, or once shutDown() was called.
    std::string waitForChange(uint64_t version, int timeoutMs);

    /// Makes any present and future waitForChange() return at once.
    void shutDown();

private:
    explicit Engine(Config config);

    void announce();
    std::string locate(const std::string& name) const;
    std::shared_ptr<NdiRuntime> runtime() const;
    std::vector<std::shared_ptr<Viewer>> viewers() const;
    std::vector<std::shared_ptr<Viewer>> viewersLocked() const;
    void startFinder();
    std::string describe(uint64_t version) const;

    const Config config_;
    const std::shared_ptr<GpuPool> gpus_;

    std::mutex adminMutex_;  ///< Held for the whole of start() and setDiscovering().
    std::unique_ptr<Finder> finder_;
    Network network_;
    bool discovering_ = true;

    mutable std::mutex mutex_;  // Guards the rest.
    std::condition_variable changed_;
    uint64_t version_ = 1;
    bool shutDown_ = false;
    NdiRuntime::LoadResult loaded_;
    bool attempted_ = false;
    std::vector<NdiSource> sources_;
    std::vector<std::weak_ptr<Viewer>> viewers_;
    bool runtimePending_ = true;  ///< It has not been loaded yet, or is being replaced. Nobody may use it.
    std::string discoveryServers_;
    int nextViewerId_ = 1;
};

}  // namespace lp

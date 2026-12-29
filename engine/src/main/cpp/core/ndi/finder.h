#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/base/worker.h"
#include "core/ndi/ndi_runtime.h"

namespace lp {

struct NdiSource {
    std::string name;  ///< "MACHINE (Channel)": the identity of a source.
    std::string url;   ///< Where it currently is. May be empty, in which case NDI resolves the name itself.
    bool operator==(const NdiSource&) const = default;
};

/// Watches the network for sources and reports the full, sorted list whenever it changes.
class Finder {
public:
    struct Options {
        bool showLocalSources = false;
        std::string groups;
        std::string extraIps;
        bool operator==(const Options&) const = default;
    };
    /// Called on the finder's thread.
    using Listener = std::function<void(const std::vector<NdiSource>&)>;

    Finder(std::shared_ptr<NdiRuntime> runtime, Options options, Listener listener);
    ~Finder();

    std::vector<NdiSource> current() const;

private:
    void run();

    const std::shared_ptr<NdiRuntime> runtime_;
    const Options options_;
    const Listener listener_;
    mutable std::mutex mutex_;
    std::vector<NdiSource> sources_;
    Worker worker_;  // Last, so the thread is joined before anything it uses goes away.
};

}  // namespace lp

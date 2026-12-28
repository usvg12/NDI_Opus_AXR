#include "core/ndi/finder.h"

#include <algorithm>
#include <utility>

#include "core/base/log.h"

namespace lp {
namespace {
constexpr const char* kTag = "Finder";
constexpr uint32_t kWaitMs = 250;  // Also bounds how long stopping takes.
}  // namespace

Finder::Finder(std::shared_ptr<NdiRuntime> runtime, Options options, Listener listener)
    : runtime_(std::move(runtime)), options_(std::move(options)), listener_(std::move(listener)) {
    worker_.start("lp-finder", ThreadRole::Normal, [this] { run(); });
}

Finder::~Finder() { worker_.stop(); }

std::vector<NdiSource> Finder::current() const {
    std::lock_guard lock(mutex_);
    return sources_;
}

void Finder::run() {
    const NdiApi& api = runtime_->api();
    NDIlib_find_create_t settings;
    settings.show_local_sources = options_.showLocalSources;
    settings.p_groups = options_.groups.empty() ? nullptr : options_.groups.c_str();
    settings.p_extra_ips = options_.extraIps.empty() ? nullptr : options_.extraIps.c_str();

    NDIlib_find_instance_t instance = nullptr;
    while (!worker_.stopping()) {
        if (!instance) {
            instance = api.find_create_v2(&settings);
            if (!instance) {
                // Happens while the network is down; it is worth retrying for as long as anyone is looking.
                LP_LOGW(kTag, "Could not start discovery, retrying");
                worker_.sleepFor(std::chrono::seconds(1));
                continue;
            }
        }
        api.find_wait_for_sources(instance, kWaitMs);

        // The returned strings are only valid until the next call on this finder, so copy them straight away.
        uint32_t count = 0;
        const NDIlib_source_t* list = api.find_get_current_sources(instance, &count);
        std::vector<NdiSource> found;
        found.reserve(list ? count : 0);
        for (uint32_t i = 0; list && i < count; ++i) {
            if (!list[i].p_ndi_name || !*list[i].p_ndi_name) continue;
            found.push_back({list[i].p_ndi_name, list[i].p_url_address ? list[i].p_url_address : ""});
        }
        std::sort(found.begin(), found.end(), [](const NdiSource& a, const NdiSource& b) { return a.name < b.name; });
        found.erase(std::unique(found.begin(), found.end(),
                                [](const NdiSource& a, const NdiSource& b) { return a.name == b.name; }),
                    found.end());

        bool changed = false;
        {
            std::lock_guard lock(mutex_);
            if (found != sources_) {
                sources_ = found;
                changed = true;
            }
        }
        if (changed && !worker_.stopping()) listener_(found);
    }
    if (instance) api.find_destroy(instance);
}

}  // namespace lp

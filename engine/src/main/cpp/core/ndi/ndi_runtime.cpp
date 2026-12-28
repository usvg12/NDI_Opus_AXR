#include "core/ndi/ndi_runtime.h"

#include <dlfcn.h>
#include <unistd.h>

#include "core/base/log.h"

namespace lp {
namespace {

constexpr const char* kTag = "NdiRuntime";

std::string lastLinkerError() {
    const char* message = dlerror();
    return message ? message : "unknown linker error";
}

/// Fills `api` from `handle`, returning the names of any required symbols that are missing.
std::string resolve(void* handle, NdiApi& api) {
    std::string missing;
#define X(name)                                                                              \
    api.name = reinterpret_cast<decltype(api.name)>(dlsym(handle, "NDIlib_" #name));         \
    if (!api.name) missing += missing.empty() ? "NDIlib_" #name : ", NDIlib_" #name;
    LP_NDI_REQUIRED(X)
#undef X
#define X(name) api.name = reinterpret_cast<decltype(api.name)>(dlsym(handle, "NDIlib_" #name));
    LP_NDI_OPTIONAL(X)
#undef X
    dlerror();  // Clear any failure left by the optional lookups.
    return missing;
}

}  // namespace

NdiRuntime::LoadResult NdiRuntime::load(const std::vector<std::string>& candidates) {
    LoadResult result;
    for (const std::string& path : candidates) {
        const bool isPath = path.find('/') != std::string::npos;
        if (isPath && access(path.c_str(), F_OK) != 0) continue;

        dlerror();
        void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            const std::string error = lastLinkerError();
            // A bare name that the linker cannot find is "not installed", not a broken file. If it names some
            // other library, though, this one exists and is missing a dependency.
            const bool absent = !isPath && error.find(path) != std::string::npos &&
                                error.find("needed by") == std::string::npos &&
                                (error.find("not found") != std::string::npos ||       // Android
                                 error.find("No such file") != std::string::npos);     // glibc
            if (!absent) {
                result.status = LoadStatus::NotLoadable;
                result.path = path;
                result.detail = error;
                LP_LOGW(kTag, "Cannot load %s: %s", path.c_str(), error.c_str());
            }
            continue;
        }

        NdiApi api;
        result.path = path;
        if (std::string missing = resolve(handle, api); !missing.empty()) {
            result.status = LoadStatus::NotNdi;
            result.detail = "missing " + missing;
            LP_LOGW(kTag, "%s is not a usable NDI runtime: %s", path.c_str(), result.detail.c_str());
            dlclose(handle);  // Nothing in it has run beyond its constructors.
            continue;
        }
        if (api.is_supported_CPU && !api.is_supported_CPU()) {
            result.status = LoadStatus::UnsupportedCpu;
            result.detail = "the runtime reports that this CPU is not supported";
            return result;
        }
        if (!api.initialize()) {
            result.status = LoadStatus::InitializeFailed;
            result.detail = "NDIlib_initialize returned false";
            return result;
        }
        result.runtime = std::shared_ptr<NdiRuntime>(new NdiRuntime(api));
        result.status = LoadStatus::Ok;
        result.detail.clear();
        LP_LOGI(kTag, "Loaded %s: %s", path.c_str(), result.runtime->version().c_str());
        return result;
    }
    return result;
}

NdiRuntime::NdiRuntime(NdiApi api) : api_(api) {
    const char* version = api_.version();
    version_ = version ? version : "unknown";
}

NdiRuntime::~NdiRuntime() { api_.destroy(); }

const char* toString(NdiRuntime::LoadStatus status) {
    switch (status) {
        case NdiRuntime::LoadStatus::Ok: return "ok";
        case NdiRuntime::LoadStatus::NotFound: return "notFound";
        case NdiRuntime::LoadStatus::NotLoadable: return "notLoadable";
        case NdiRuntime::LoadStatus::NotNdi: return "notNdi";
        case NdiRuntime::LoadStatus::UnsupportedCpu: return "unsupportedCpu";
        case NdiRuntime::LoadStatus::InitializeFailed: return "initializeFailed";
    }
    return "?";
}

}  // namespace lp

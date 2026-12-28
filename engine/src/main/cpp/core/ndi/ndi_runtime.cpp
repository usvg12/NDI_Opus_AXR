#include "core/ndi/ndi_runtime.h"

#include <dlfcn.h>
#include <unistd.h>

#include <charconv>
#include <cstddef>
#include <system_error>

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

NdiVersion parseNdiVersion(std::string_view text) {
    // It comes last, after a date and a time.
    while (!text.empty()) {
        const std::size_t space = text.find_last_of(" \t\r\n");
        const std::string_view word = space == std::string_view::npos ? text : text.substr(space + 1);
        text = text.substr(0, text.size() - word.size() - (space == std::string_view::npos ? 0 : 1));
        const char* const end = word.data() + word.size();
        NdiVersion v;
        const auto major = std::from_chars(word.data(), end, v.major);
        if (major.ec != std::errc() || major.ptr == end || *major.ptr != '.') continue;
        const auto minor = std::from_chars(major.ptr + 1, end, v.minor);
        if (minor.ec == std::errc() && v.major >= 0 && v.minor >= 0) return v;
    }
    return {};
}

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
        } else if (api.is_supported_CPU && !api.is_supported_CPU()) {
            result.status = LoadStatus::UnsupportedCpu;
            result.detail = "it reports that this CPU is not supported";
        } else if (!api.initialize()) {
            result.status = LoadStatus::InitializeFailed;
            result.detail = "NDIlib_initialize returned false";
        } else {
            result.status = LoadStatus::Ok;
        }
        if (result.status != LoadStatus::Ok) {
            LP_LOGW(kTag, "%s is not a usable NDI runtime: %s", path.c_str(), result.detail.c_str());
            // Nothing in it is running. Were it to stay, the linker would take it for any other of the same name.
            dlclose(handle);
            continue;
        }
        result.runtime = std::shared_ptr<NdiRuntime>(new NdiRuntime(api));
        result.detail.clear();
        LP_LOGI(kTag, "Loaded %s: %s", path.c_str(), result.runtime->version().c_str());
        return result;
    }
    return result;
}

NdiRuntime::NdiRuntime(NdiApi api) : api_(api) {
    const char* version = api_.version();
    version_ = version ? version : "unknown";
    parsedVersion_ = parseNdiVersion(version_);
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

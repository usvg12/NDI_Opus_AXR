#pragma once

#include <compare>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The headers come from the vendor; silence their style, not ours.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include "Processing.NDI.Lib.h"
#pragma GCC diagnostic pop

namespace lp {

// Entry points the receiver cannot work without.
#define LP_NDI_REQUIRED(X)          \
    X(initialize)                   \
    X(destroy)                      \
    X(version)                      \
    X(find_create_v2)               \
    X(find_destroy)                 \
    X(find_get_current_sources)     \
    X(find_wait_for_sources)        \
    X(recv_create_v3)               \
    X(recv_destroy)                 \
    X(recv_capture_v3)              \
    X(recv_free_video_v2)           \
    X(recv_free_audio_v3)           \
    X(recv_free_metadata)           \
    X(recv_free_string)             \
    X(recv_send_metadata)           \
    X(recv_set_tally)               \
    X(recv_get_performance)         \
    X(recv_get_queue)               \
    X(recv_get_no_connections)

// Entry points that add a feature. They may be null, so callers go through the checked wrappers in Receiver.
#define LP_NDI_OPTIONAL(X)          \
    X(is_supported_CPU)             \
    X(recv_add_connection_metadata) \
    X(recv_get_web_control)         \
    X(recv_ptz_is_supported)        \
    X(recv_ptz_zoom_speed)          \
    X(recv_ptz_pan_tilt_speed)      \
    X(recv_ptz_store_preset)        \
    X(recv_ptz_recall_preset)       \
    X(recv_ptz_auto_focus)          \
    X(recv_ptz_focus_speed)         \
    X(recv_ptz_white_balance_auto)  \
    X(recv_ptz_exposure_auto)       \
    X(recv_advertiser_create)       \
    X(recv_advertiser_destroy)      \
    X(recv_advertiser_add_receiver) \
    X(recv_advertiser_del_receiver)

struct NdiApi {
#define X(name) decltype(&::NDIlib_##name) name = nullptr;
    LP_NDI_REQUIRED(X)
    LP_NDI_OPTIONAL(X)
#undef X
};

struct NdiVersion {
    int major = 0, minor = 0;
    auto operator<=>(const NdiVersion&) const = default;
};

/// Finds the version in the runtime's description of itself, "NDI SDK LINUX 10:14:14 Nov 6 2026 6.4.0.2".
/// 0.0, older than anything, if there is none.
NdiVersion parseNdiVersion(std::string_view text);

/// The NDI runtime library, opened at run time.
///
/// The library stays mapped for the life of the process: it owns threads whose code must not disappear.
class NdiRuntime {
public:
    enum class LoadStatus {
        Ok,
        NotFound,         ///< None of the candidate paths could be opened because none exists.
        NotLoadable,      ///< Found, but the dynamic linker rejected it (wrong ABI, page size, corrupt...).
        NotNdi,           ///< Loaded, but required entry points are missing.
        UnsupportedCpu,
        InitializeFailed,
    };
    struct LoadResult {
        std::shared_ptr<NdiRuntime> runtime;
        LoadStatus status = LoadStatus::NotFound;
        std::string path;
        std::string detail;  ///< The linker's own words, or the missing symbols.
    };

    /// Tries each candidate (an absolute path, or a bare name for the linker to resolve) in order.
    static LoadResult load(const std::vector<std::string>& candidates);

    ~NdiRuntime();
    NdiRuntime(const NdiRuntime&) = delete;
    NdiRuntime& operator=(const NdiRuntime&) = delete;

    const NdiApi& api() const { return api_; }
    const std::string& version() const { return version_; }
    bool isAtLeast(NdiVersion wanted) const { return parsedVersion_ >= wanted; }

private:
    explicit NdiRuntime(NdiApi api);

    NdiApi api_;
    std::string version_;
    NdiVersion parsedVersion_;
};

const char* toString(NdiRuntime::LoadStatus status);

}  // namespace lp

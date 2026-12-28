#pragma once

#include <string>

namespace lp {

/// Network preferences, written to the JSON file the NDI runtime reads (`ndi-config.v1.json`).
struct NdiNetworkConfig {
    std::string extraIps;          ///< Comma-separated machines to query directly, for networks without mDNS.
    std::string discoveryServers;  ///< Comma-separated NDI Discovery Server addresses.
    std::string groups;            ///< Comma-separated receive groups, such as "cameras,studio 1"; empty means the public group.

    /// Off by default. Access points send multicast at a low basic rate without acknowledgements, so it is the
    /// wrong transport for a headset; switching it off makes the sender fall back to unicast.
    bool allowMulticast = false;

    bool operator==(const NdiNetworkConfig&) const = default;
};

/// Removes anything that is not part of a host list (spaces, empty entries, control characters).
std::string normalizeHostList(const std::string& text);

/// The same for names, which may have spaces in them but not around them: the runtime takes "studio 1 " for another
/// group than "studio 1".
std::string normalizeGroupList(const std::string& text);

std::string toNdiConfigJson(const NdiNetworkConfig& config);

/// Writes the file into `directory` and points NDI_CONFIG_DIR at it. Must be called before the runtime is
/// initialised. The file is replaced atomically, so the runtime can never read half of it.
bool installNdiConfig(const std::string& directory, const NdiNetworkConfig& config);

}  // namespace lp

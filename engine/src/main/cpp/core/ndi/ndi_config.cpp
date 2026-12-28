#include "core/ndi/ndi_config.h"

#include <sys/stat.h>

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/base/json.h"
#include "core/base/log.h"

namespace lp {
namespace {

constexpr const char* kTag = "NdiConfig";

bool isHostChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' ||
           c == ':' || c == '_' || c == '[' || c == ']' || c == '%';
}

}  // namespace

std::string normalizeHostList(const std::string& text) {
    std::string out;
    std::string entry;
    const auto flush = [&] {
        if (entry.empty()) return;
        if (!out.empty()) out += ',';
        out += entry;
        entry.clear();
    };
    for (char c : text) {
        if (isHostChar(c)) entry += c;
        else flush();  // Commas, semicolons, spaces and newlines all separate entries.
    }
    flush();
    return out;
}

std::string normalizeGroupList(const std::string& text) {
    std::string out;
    std::string entry;
    const auto flush = [&] {
        const std::size_t first = entry.find_first_not_of(' ');
        if (first != std::string::npos) {
            if (!out.empty()) out += ',';
            out += entry.substr(first, entry.find_last_not_of(' ') - first + 1);
        }
        entry.clear();
    };
    for (char c : text) {
        if (c == ',' || c == '\n' || c == '\r') flush();
        else entry += c == '\t' ? ' ' : c;
    }
    flush();
    return out;
}

std::string toNdiConfigJson(const NdiNetworkConfig& config) {
    JsonWriter json;
    json.beginObject().key("ndi").beginObject();
    json.key("networks").beginObject();
    json.field("ips", normalizeHostList(config.extraIps));
    json.field("discovery", normalizeHostList(config.discoveryServers));
    json.endObject();
    if (const std::string groups = normalizeGroupList(config.groups); !groups.empty()) {
        json.key("groups").beginObject().field("recv", groups).endObject();
    }
    json.key("multicast").beginObject().key("recv").beginObject();
    json.field("enable", config.allowMulticast);
    json.endObject().endObject();
    json.endObject().endObject();
    return json.str();
}

bool installNdiConfig(const std::string& directory, const NdiNetworkConfig& config) {
    if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) {
        LP_LOGE(kTag, "Cannot create %s: %s", directory.c_str(), std::strerror(errno));
        return false;
    }
    const std::string path = directory + "/ndi-config.v1.json";
    const std::string temporary = path + ".tmp";
    const std::string json = toNdiConfigJson(config);

    std::FILE* file = std::fopen(temporary.c_str(), "we");
    if (!file) {
        LP_LOGE(kTag, "Cannot write %s: %s", temporary.c_str(), std::strerror(errno));
        return false;
    }
    const bool written = std::fwrite(json.data(), 1, json.size(), file) == json.size();
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed || std::rename(temporary.c_str(), path.c_str()) != 0) {
        LP_LOGE(kTag, "Cannot save %s: %s", path.c_str(), std::strerror(errno));
        std::remove(temporary.c_str());
        return false;
    }
    setenv("NDI_CONFIG_DIR", directory.c_str(), 1);
    return true;
}

}  // namespace lp

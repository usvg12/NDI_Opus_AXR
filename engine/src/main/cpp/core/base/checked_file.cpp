#include "core/base/checked_file.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace lp {
namespace {

constexpr long kLargest = 64 << 20;

/// FNV-1a: not a protection against anyone, but damage does not go unnoticed.
uint64_t checksum(const std::vector<char>& data) {
    uint64_t sum = 0xcbf29ce484222325;
    for (const char c : data) sum = (sum ^ static_cast<uint8_t>(c)) * 0x100000001b3;
    return sum;
}

}  // namespace

bool saveChecked(const std::string& path, const std::vector<char>& data) {
    static std::atomic<int> writers{0};
    const std::string temporary = path + "." + std::to_string(writers++) + ".tmp";
    std::FILE* f = std::fopen(temporary.c_str(), "wb");
    if (!f) return false;
    const uint64_t sum = checksum(data);
    const bool written = std::fwrite(&sum, sizeof sum, 1, f) == 1 && std::fwrite(data.data(), 1, data.size(), f) == data.size();
    if (std::fclose(f) == 0 && written && std::rename(temporary.c_str(), path.c_str()) == 0) return true;
    std::remove(temporary.c_str());
    return false;
}

std::vector<char> loadChecked(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::vector<char> data;
    uint64_t sum = 0;
    const long size = std::fseek(f, 0, SEEK_END) == 0 ? std::ftell(f) - static_cast<long>(sizeof sum) : 0;
    if (size > 0 && size <= kLargest && std::fseek(f, 0, SEEK_SET) == 0) {
        data.resize(static_cast<std::size_t>(size));
        const bool whole = std::fread(&sum, sizeof sum, 1, f) == 1 && std::fread(data.data(), 1, data.size(), f) == data.size();
        if (!whole || sum != checksum(data)) data.clear();
    }
    std::fclose(f);
    return data;
}

}  // namespace lp

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace lp {

/// Writes compact JSON. Commas and escaping are handled here so callers cannot get them wrong; invalid UTF-8
/// (network metadata is not always clean) is replaced rather than passed through.
class JsonWriter {
public:
    JsonWriter& beginObject() { return open('{'); }
    JsonWriter& endObject() { return close('}'); }
    JsonWriter& beginArray() { return open('['); }
    JsonWriter& endArray() { return close(']'); }

    JsonWriter& key(std::string_view name) {
        separate();
        quote(name);
        out_ += ':';
        afterKey_ = true;
        return *this;
    }

    JsonWriter& value(std::string_view text) {
        separate();
        quote(text);
        return *this;
    }
    JsonWriter& value(const char* text) { return value(std::string_view(text ? text : "")); }
    JsonWriter& value(bool b) { return raw(b ? "true" : "false"); }
    JsonWriter& value(int v) { return raw(std::to_string(v)); }
    JsonWriter& value(int64_t v) { return raw(std::to_string(v)); }
    JsonWriter& value(uint64_t v) { return raw(std::to_string(v)); }
    JsonWriter& value(double v) {
        if (!std::isfinite(v)) return raw("null");
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.6g", v);
        return raw(buffer);
    }

    template <class T>
    JsonWriter& field(std::string_view name, const T& v) {
        key(name);
        return value(v);
    }

    const std::string& str() const { return out_; }

private:
    JsonWriter& open(char c) {
        separate();
        out_ += c;
        first_.push_back(true);
        return *this;
    }

    JsonWriter& close(char c) {
        if (!first_.empty()) first_.pop_back();
        out_ += c;
        return *this;
    }

    JsonWriter& raw(std::string_view text) {
        separate();
        out_ += text;
        return *this;
    }

    void separate() {
        if (afterKey_) {
            afterKey_ = false;
            return;
        }
        if (first_.empty()) return;
        if (!first_.back()) out_ += ',';
        first_.back() = false;
    }

    void quote(std::string_view text);

    std::string out_;
    std::vector<bool> first_;
    bool afterKey_ = false;
};

/// Number of bytes in the valid UTF-8 sequence at the start of `text`, or 0 if it is malformed.
std::size_t utf8SequenceLength(std::string_view text);

}  // namespace lp

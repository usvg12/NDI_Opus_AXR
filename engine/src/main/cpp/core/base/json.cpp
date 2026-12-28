#include "core/base/json.h"

namespace lp {

std::size_t utf8SequenceLength(std::string_view text) {
    if (text.empty()) return 0;
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const auto continuation = [&](std::size_t i) { return i < text.size() && (byte(i) & 0xC0) == 0x80; };
    const unsigned char lead = byte(0);
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return continuation(1) ? 2 : 0;
    if (lead >= 0xE0 && lead <= 0xEF) {
        if (!continuation(1) || !continuation(2)) return 0;
        if (lead == 0xE0 && byte(1) < 0xA0) return 0;  // Overlong.
        if (lead == 0xED && byte(1) > 0x9F) return 0;  // Surrogate.
        return 3;
    }
    if (lead >= 0xF0 && lead <= 0xF4) {
        if (!continuation(1) || !continuation(2) || !continuation(3)) return 0;
        if (lead == 0xF0 && byte(1) < 0x90) return 0;  // Overlong.
        if (lead == 0xF4 && byte(1) > 0x8F) return 0;  // Beyond U+10FFFF.
        return 4;
    }
    return 0;
}

void JsonWriter::quote(std::string_view text) {
    out_ += '"';
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        switch (c) {
            case '"': out_ += "\\\""; ++i; continue;
            case '\\': out_ += "\\\\"; ++i; continue;
            case '\n': out_ += "\\n"; ++i; continue;
            case '\r': out_ += "\\r"; ++i; continue;
            case '\t': out_ += "\\t"; ++i; continue;
            default: break;
        }
        if (c < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out_ += buffer;
            ++i;
            continue;
        }
        const std::size_t length = utf8SequenceLength(text.substr(i));
        if (length == 0) {
            out_ += "\xEF\xBF\xBD";  // U+FFFD
            ++i;
        } else {
            out_.append(text.substr(i, length));
            i += length;
        }
    }
    out_ += '"';
}

}  // namespace lp

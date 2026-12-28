#include "core/base/json.h"

#include <cstdio>

#include "core/base/unicode.h"

namespace lp {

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

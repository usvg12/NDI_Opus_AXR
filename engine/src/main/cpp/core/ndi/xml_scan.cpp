#include "core/ndi/xml_scan.h"

#include <cstddef>
#include <cstdint>

namespace lp {
namespace {

// More than any sender has to say. Whoever sends more should not be able to keep us busy with it.
constexpr std::size_t kLongestText = 1 << 20;
constexpr std::size_t kLongestEntity = 11;  // Such as "&#x010FFFF;".

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool isNameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
           c == '.' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/// Decodes the numeric part of "&#...;". Returns false if it is not a number.
bool parseCharacterReference(std::string_view digits, uint32_t& value) {
    int base = 10;
    if (!digits.empty() && (digits[0] == 'x' || digits[0] == 'X')) {
        base = 16;
        digits.remove_prefix(1);
    }
    if (digits.empty() || digits.size() > 7) return false;
    value = 0;
    for (char c : digits) {
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        value = value * static_cast<uint32_t>(base) + static_cast<uint32_t>(d);
    }
    return true;
}

std::string decodeEntities(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '&') {
            out += text[i++];
            continue;
        }
        const std::size_t length = text.substr(i, kLongestEntity).find(';');
        if (length == std::string_view::npos) {
            out += text[i++];  // A stray ampersand: common in hand-written metadata, keep it literally.
            continue;
        }
        const std::string_view entity = text.substr(i + 1, length - 1);
        uint32_t cp = 0;
        if (entity == "amp") out += '&';
        else if (entity == "lt") out += '<';
        else if (entity == "gt") out += '>';
        else if (entity == "quot") out += '"';
        else if (entity == "apos") out += '\'';
        else if (!entity.empty() && entity[0] == '#' && parseCharacterReference(entity.substr(1), cp)) appendUtf8(out, cp);
        else out.append(text.substr(i, length + 1));
        i += length + 1;
    }
    return out;
}

bool startsWith(std::string_view text, std::size_t at, std::string_view prefix) {
    return text.substr(at, prefix.size()) == prefix;
}

/// Index just past `terminator`, or the end of the text if it never appears.
std::size_t skipPast(std::string_view text, std::size_t from, std::string_view terminator) {
    const std::size_t at = text.find(terminator, from);
    return at == std::string_view::npos ? text.size() : at + terminator.size();
}

}  // namespace

const std::string* XmlElement::find(std::string_view attribute) const {
    for (const auto& [key, value] : attributes) {
        if (key == attribute) return &value;
    }
    return nullptr;
}

std::string XmlElement::get(std::string_view attribute, std::string_view fallback) const {
    const std::string* value = find(attribute);
    return value ? *value : std::string(fallback);
}

void scanXml(std::string_view xml, const std::function<bool(const XmlElement&)>& visit) {
    xml = xml.substr(0, kLongestText);
    std::size_t i = 0;
    while (i < xml.size()) {
        i = xml.find('<', i);
        if (i == std::string_view::npos) return;
        if (startsWith(xml, i, "<!--")) {
            i = skipPast(xml, i + 4, "-->");
            continue;
        }
        if (startsWith(xml, i, "<![CDATA[")) {
            i = skipPast(xml, i + 9, "]]>");
            continue;
        }
        ++i;
        if (i >= xml.size()) return;
        if (xml[i] == '/' || xml[i] == '?' || xml[i] == '!') {
            i = skipPast(xml, i, ">");
            continue;
        }

        XmlElement element;
        const std::size_t nameStart = i;
        while (i < xml.size() && isNameChar(xml[i])) ++i;
        element.name = std::string(xml.substr(nameStart, i - nameStart));
        if (element.name.empty()) continue;

        bool wellFormed = false;
        while (i < xml.size()) {
            while (i < xml.size() && isSpace(xml[i])) ++i;
            if (i >= xml.size()) break;
            if (xml[i] == '>') {
                ++i;
                wellFormed = true;
                break;
            }
            if (xml[i] == '/') {
                ++i;
                continue;
            }
            if (xml[i] == '<') break;  // The tag was never closed: treat what we have as malformed.
            const std::size_t keyStart = i;
            while (i < xml.size() && isNameChar(xml[i])) ++i;
            const std::string_view key = xml.substr(keyStart, i - keyStart);
            if (key.empty()) {
                ++i;  // Unexpected character; step over it.
                continue;
            }
            while (i < xml.size() && isSpace(xml[i])) ++i;
            if (i >= xml.size() || xml[i] != '=') {
                element.attributes.emplace_back(std::string(key), std::string());
                continue;
            }
            ++i;
            while (i < xml.size() && isSpace(xml[i])) ++i;
            if (i >= xml.size()) break;
            if (xml[i] == '"' || xml[i] == '\'') {
                const char quote = xml[i++];
                const std::size_t end = xml.find(quote, i);
                if (end == std::string_view::npos) {
                    i = xml.size();
                    break;
                }
                element.attributes.emplace_back(std::string(key), decodeEntities(xml.substr(i, end - i)));
                i = end + 1;
            } else {
                const std::size_t valueStart = i;
                while (i < xml.size() && !isSpace(xml[i]) && xml[i] != '>' && xml[i] != '/' && xml[i] != '<') ++i;
                element.attributes.emplace_back(std::string(key), decodeEntities(xml.substr(valueStart, i - valueStart)));
            }
        }
        if (wellFormed && !visit(element)) return;
    }
}

std::optional<XmlElement> findXmlElement(std::string_view xml, std::string_view name) {
    std::optional<XmlElement> found;
    scanXml(xml, [&](const XmlElement& element) {
        if (element.name != name) return true;
        found = element;
        return false;
    });
    return found;
}

std::string escapeXml(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c;
        }
    }
    return out;
}

}  // namespace lp

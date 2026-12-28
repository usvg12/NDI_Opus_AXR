#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lp {

/// One start (or self-closing) tag.
struct XmlElement {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;

    /// The attribute's decoded value, or nullptr.
    const std::string* find(std::string_view attribute) const;
    std::string get(std::string_view attribute, std::string_view fallback = {}) const;
};

/// Visits every start tag in document order, at any nesting depth. NDI metadata comes from arbitrary senders,
/// so this never fails: malformed markup is skipped and scanning resumes at the next tag. Return false from
/// `visit` to stop early.
void scanXml(std::string_view xml, const std::function<bool(const XmlElement&)>& visit);

/// The first element called `name`, wherever it is nested.
std::optional<XmlElement> findXmlElement(std::string_view xml, std::string_view name);

/// Escapes text for use inside a double-quoted attribute.
std::string escapeXml(std::string_view text);

}  // namespace lp

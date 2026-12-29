#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace lp {

/// Length in bytes of the UTF-8 sequence `text` starts with, or 0 if it is not a valid one.
std::size_t utf8SequenceLength(std::string_view text);

/// Conversions between what the engine and Java use. JNI's own "UTF" functions speak a dialect that garbles
/// anything outside the basic plane, such as the emoji people do put in source names. Whatever is not valid
/// becomes U+FFFD.
std::u16string utf8ToUtf16(std::string_view text);
std::string utf16ToUtf8(std::u16string_view text);

}  // namespace lp

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace Clavix::Text {

/// UTF-8 helpers shared by the buffer, the session and the front-end.
///
/// Everything here is tolerant of malformed input: an invalid sequence counts
/// as one codepoint so cursor arithmetic can never walk off a line.

[[nodiscard]] auto CodepointCount(std::string_view text) noexcept -> std::size_t;

/// Byte length of the codepoint starting at `byteOffset` (0 at end of text).
[[nodiscard]] auto CodepointLength(std::string_view text, std::size_t byteOffset) noexcept
    -> std::size_t;

/// Byte offset of the codepoint at `index`, clamped to text.size().
[[nodiscard]] auto ByteOffsetAt(std::string_view text, std::size_t index) noexcept -> std::size_t;

/// Decode the single codepoint starting at `byteOffset`; U+FFFD for malformed
/// input and 0 past the end.
[[nodiscard]] auto CodepointAt(std::string_view text, std::size_t byteOffset) noexcept -> char32_t;

[[nodiscard]] auto DecodeUtf8(std::string_view text) -> std::u32string;

void AppendUtf8(std::string& target, char32_t codepoint);

/// Drop the last codepoint (used by the command line backspace).
void RemoveLastCodepoint(std::string& text);

/// Terminal columns a single codepoint occupies: 2 for East Asian wide and
/// emoji, 0 for combining marks, joiners and variation selectors, 1 otherwise.
[[nodiscard]] auto CodepointWidth(char32_t codepoint) noexcept -> std::size_t;

/// Total display width of `text` in columns. A line of CJK is twice as wide as
/// its codepoint count, which is why cursor columns and screen columns are not
/// the same thing.
[[nodiscard]] auto DisplayWidth(std::string_view text) noexcept -> std::size_t;

} // namespace Clavix::Text

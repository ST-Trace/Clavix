#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace Clavix::Core {

/// Tab stop width used when a line is drawn. This is only a default: the real
/// value comes from the configuration and belongs to the renderer, so the buffer
/// keeps real `\t` and files round-trip untouched.
inline constexpr std::size_t kTabWidth = 4;

/// A line with tabs turned into spaces, plus a codepoint-index -> byte-offset
/// map into the expanded text.
///
/// The renderer slices the expanded string at character boundaries (caret,
/// selection edges) without walking the line again for every slice.
struct ExpandedLine {
    std::string text;
    /// `offsets[i]` is the byte offset of codepoint i in `text`; the vector has
    /// `codepointCount + 1` entries and `offsets.back() == text.size()`.
    std::vector<std::size_t> offsets;
};

/// Expand `line` to display text. Every `\t` becomes the spaces needed to reach
/// the next multiple of `tabWidth` (kTabWidth when omitted).
[[nodiscard]] auto ExpandLine(std::string_view line, std::size_t tabWidth = kTabWidth)
    -> ExpandedLine;

} // namespace Clavix::Core

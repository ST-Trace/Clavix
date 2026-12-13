#pragma once

#include <cstdint>
#include <vector>

#include "clavix/surface/Canvas.hpp"

namespace Clavix::Protocol {

/// One run of changed cells on a single row.
///
/// A frame never carries the whole screen: the renderer keeps the previous frame
/// and only emits the rows that actually differ, which is what keeps a remote
/// session usable over a slow link.
struct FrameRow {
    std::uint16_t row{0};
    std::uint16_t column{0};
    std::vector<Surface::Cell> cells{};
};

/// One presented frame, as the front-end sees it.
///
/// Everything here is already decided: which glyph sits in which cell, its width,
/// its colours and attributes, where the caret is. The front-end does no layout,
/// no tab expansion and no style resolution -- it paints and nothing else.
struct Frame {
    Surface::Size size{};
    Surface::Point cursor{};
    bool cursorVisible{false};
    std::vector<FrameRow> rows{};
    /// Monotonic frame counter, for debugging and for the future wire protocol.
    std::uint32_t sequence{0};
    /// Changes when the back-end is replaced or restarted; the front-end must ask
    /// for a full repaint when it differs from the last one it saw.
    std::uint64_t epoch{1};
    /// True when `rows` covers the whole surface (first frame, resize, reconnect).
    bool full{true};
};

} // namespace Clavix::Protocol

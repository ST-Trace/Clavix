#pragma once

#include <cstddef>
#include <cstdint>

#include "clavix/core/View.hpp"
#include "clavix/surface/Canvas.hpp"

namespace Clavix::Core {

/// Everything the renderer needs that is not part of the document state.
struct RenderOptions {
    std::size_t tabWidth{4};
    bool lineNumbers{true};
    /// Reserved: colours will come from a theme here. Until then the renderer
    /// expresses emphasis with Reverse / Dim / Bold, which follow whatever palette
    /// the user's terminal already has.
    std::uint8_t colorDepth{24};
};

/// Turns one view snapshot into one frame of cells.
///
/// This is the piece that used to live in the front-end: tab expansion, the line
/// number gutter, selection slicing, the caret and both bottom rows are all layout
/// decisions, so they are made here, once, behind the command layer. A terminal
/// front-end and a GUI front-end then differ only in how they paint the cells.
///
/// The renderer owns a persistent canvas: it repaints every cell each frame and
/// lets `Canvas::Present()` diff the result, which is what keeps `Render` a pure
/// function of its arguments while still producing a minimal damage rectangle.
class Renderer {
public:
    void SetOptions(const RenderOptions& options) noexcept { _options = options; }
    [[nodiscard]] auto Options() const noexcept -> const RenderOptions& { return _options; }

    /// The text area inside a full terminal `viewport`: the line-number gutter
    /// and the two bottom rows removed. The only place that split is computed;
    /// the server hands the result straight to `Session::SetViewport`.
    [[nodiscard]] auto TextViewport(Surface::Size viewport, std::size_t lineCount) const noexcept
        -> Surface::Size;

    /// Layout `view` at `viewport` and return the cells that changed since the
    /// previous call. An empty rectangle means the screen is already up to date.
    [[nodiscard]] auto Render(const ViewState& view, Surface::Size viewport) -> Surface::Rect;

    [[nodiscard]] auto Canvas() const noexcept -> const Surface::Canvas& { return _canvas; }
    [[nodiscard]] auto Cursor() const noexcept -> Surface::Point { return _cursor; }
    [[nodiscard]] auto CursorVisible() const noexcept -> bool { return _cursorVisible; }

    /// Force the next `Render` to report the whole surface (after a reconnect).
    void Invalidate() { _canvas.Invalidate(); }

private:
    void RenderLine(const ViewState& view, std::size_t rowIndex, std::size_t screenRow,
                    std::size_t gutter, std::size_t columns);
    void RenderStatus(const ViewState& view, Surface::Size viewport);
    void RenderMessage(const ViewState& view, Surface::Size viewport);

    Surface::Canvas _canvas;
    RenderOptions _options{};
    Surface::Point _cursor{};
    bool _cursorVisible{false};
};

} // namespace Clavix::Core

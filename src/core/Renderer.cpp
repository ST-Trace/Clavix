#include "clavix/core/Renderer.hpp"

#include "clavix/core/TextLayout.hpp"
#include "clavix/text/Utf8.hpp"

#include <algorithm>
#include <format>
#include <string>
#include <string_view>

namespace Clavix::Core {

using namespace Clavix::Text;
using Surface::Point;
using Surface::Rect;
using Surface::Size;
using Surface::Style;
using Surface::TextAttribute;

namespace {

/// The status line plus the message / command line.
constexpr std::size_t kBottomRows = 2;

/// Width of the line-number gutter in cells, including the separator space.
[[nodiscard]] auto GutterWidth(std::size_t lineCount, bool enabled) -> std::size_t {
    if (!enabled) {
        return 0;
    }
    auto digits = std::size_t{1};
    for (auto value = std::max<std::size_t>(lineCount, 1U); value >= 10U; value /= 10U) {
        ++digits;
    }
    return digits + 1U;
}

} // namespace

auto Renderer::TextViewport(Size viewport, std::size_t lineCount) const noexcept -> Size {
    const auto rows = (viewport.rows >= 3U) ? viewport.rows - kBottomRows : viewport.rows;
    const auto gutter = GutterWidth(lineCount, _options.lineNumbers);
    const auto columns = (viewport.columns > gutter) ? viewport.columns - gutter : 0U;
    return Size{.columns = columns, .rows = rows};
}

auto Renderer::Render(const ViewState& view, Size viewport) -> Rect {
    _cursorVisible = false;

    if (viewport.columns == 0 || viewport.rows == 0) {
        return Rect{};
    }

    if (!(_canvas.GetSize() == viewport)) {
        // A resize is always a full repaint; Canvas::Resize invalidates for us.
        _canvas.Resize(viewport);
    } else {
        _canvas.Reset(Style::Default());
    }

    const auto hasBottomRows = viewport.rows >= 3U;
    const auto textRows = hasBottomRows ? viewport.rows - kBottomRows : viewport.rows;
    const auto gutter = GutterWidth(view.lineCount, _options.lineNumbers);

    for (std::size_t offset = 0; offset < textRows; ++offset) {
        RenderLine(view, view.firstRow + offset, offset, gutter, viewport.columns);
    }

    if (hasBottomRows) {
        RenderStatus(view, viewport);
        RenderMessage(view, viewport);
    }

    return _canvas.Present();
}

void Renderer::RenderLine(const ViewState& view, std::size_t rowIndex, std::size_t screenRow,
                          std::size_t gutter, std::size_t columns) {
    const auto dim = Style::Default().WithAttribute(TextAttribute::Dim);

    if (_options.lineNumbers && gutter > 0) {
        const auto label = std::format("{:>{}} ", rowIndex + 1U, gutter - 1U);
        _canvas.DrawString(Point{.column = 0, .row = screenRow}, label, dim);
    }

    if (rowIndex >= view.lineCount) {
        // Past the end of the document: the classic `~` column.
        _canvas.DrawString(Point{.column = gutter, .row = screenRow}, "~", dim);
        return;
    }

    if (rowIndex < view.firstRow) {
        return;
    }
    const auto windowIndex = rowIndex - view.firstRow;
    if (windowIndex >= view.visibleLines.size()) {
        // The snapshot only carries the visible window; a row outside it stays
        // blank rather than being read from the live buffer.
        return;
    }

    const auto expanded = ExpandLine(view.visibleLines[windowIndex], _options.tabWidth);
    const auto count = expanded.offsets.empty() ? std::size_t{0} : expanded.offsets.size() - 1U;

    const bool caretRow =
        rowIndex == view.cursor.row && view.editorMode != Mode::Command;

    // Selection extent for this row, in codepoints of the unexpanded line.
    bool selected = false;
    std::size_t selectionBegin = 0;
    std::size_t selectionEnd = 0;
    if (view.hasSelection && rowIndex >= view.selectionBegin.row &&
        rowIndex <= view.selectionEnd.row) {
        selected = true;
        if (view.selectionLinewise) {
            selectionBegin = 0;
            selectionEnd = (count == 0) ? 0 : count - 1U;
        } else {
            selectionBegin = (rowIndex == view.selectionBegin.row) ? view.selectionBegin.column : 0;
            selectionEnd = (rowIndex == view.selectionEnd.row)
                               ? view.selectionEnd.column
                               : ((count == 0) ? 0 : count - 1U);
        }
    }

    const auto firstColumn = std::min(view.firstColumn, count);
    std::size_t column = gutter;
    std::size_t caretColumn = gutter;
    bool caretPlaced = false;

    for (std::size_t index = firstColumn; index < count; ++index) {
        const auto begin = expanded.offsets[index];
        const auto end = expanded.offsets[index + 1U];
        const auto codepoint = CodepointAt(expanded.text, begin);
        const auto width = CodepointWidth(codepoint);
        if (column + width > columns) {
            break;
        }

        const bool inSelection = selected && index >= selectionBegin && index <= selectionEnd;
        const bool caretHere = caretRow && index == view.cursor.column;

        auto style = Style::Default();
        if (inSelection) {
            style = style.WithAttribute(TextAttribute::Reverse);
        }
        if (caretHere) {
            // Reverse is the one emphasis that follows the user's own palette, so
            // the caret never fights the terminal theme.
            style = style.WithAttribute(TextAttribute::Reverse);
            if (inSelection) {
                style = style.WithAttribute(TextAttribute::Bold);
            }
            caretColumn = column;
            caretPlaced = true;
        }

        _canvas.DrawString(Point{.column = column, .row = screenRow},
                           expanded.text.substr(begin, end - begin), style);
        column += width;
    }

    // A caret parked past the last character still needs a cell to sit on, but
    // only when that cell is actually on screen.
    if (caretRow && !caretPlaced && view.cursor.column >= firstColumn && column < columns) {
        caretColumn = column;
        caretPlaced = true;
        _canvas.DrawString(Point{.column = column, .row = screenRow}, " ",
                           Style::Default().WithAttribute(TextAttribute::Reverse));
    }

    if (caretPlaced) {
        _cursor = Point{.column = caretColumn, .row = screenRow};
        _cursorVisible = true;
    }
}

void Renderer::RenderStatus(const ViewState& view, Size viewport) {
    const auto row = viewport.rows - kBottomRows;
    const auto reversed = Style::Default().WithAttribute(TextAttribute::Reverse);
    _canvas.FillRect(Rect{.column = 0, .row = row, .width = viewport.columns, .height = 1}, " ",
                     reversed);

    // The mode chip is a hole in the inverted band, the same trick Vim uses.
    const auto mode = std::format(" {} ", ModeName(view.editorMode));
    _canvas.DrawString(Point{.column = 0, .row = row}, mode, Style::Default());

    auto file = view.fileName;
    if (view.modified) {
        file += " [+]";
    }
    _canvas.DrawString(Point{.column = mode.size() + 1U, .row = row}, file, Style::Default());

    // Operation tree state: `u` when something can be undone, `r` when a branch can
    // be redone.
    std::string trail;
    if (view.canUndo) {
        trail += "u ";
    }
    if (view.canRedo) {
        trail += "r ";
    }

    const auto position = std::format("{}{}:{}", trail, view.cursor.row + 1U,
                                      view.cursor.column + 1U);
    if (position.size() + 1U < viewport.columns) {
        _canvas.DrawString(
            Point{.column = viewport.columns - position.size() - 1U, .row = row}, position,
            Style::Default());
    }
}

void Renderer::RenderMessage(const ViewState& view, Size viewport) {
    const auto row = viewport.rows - 1;
    const auto dim = Style::Default().WithAttribute(TextAttribute::Dim);

    if (view.editorMode == Mode::Command) {
        const auto line = ":" + view.commandLine;
        _canvas.DrawString(Point{.column = 0, .row = row}, line, Style::Default());
        _cursor = Point{.column = DisplayWidth(line), .row = row};
        _cursorVisible = true;
        return;
    }

    if (!view.status.empty()) {
        _canvas.DrawString(Point{.column = 0, .row = row}, view.status, dim);
    }
}

} // namespace Clavix::Core

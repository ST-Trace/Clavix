#include "clavix/surface/Canvas.hpp"

#include "clavix/text/Utf8.hpp"

#include <algorithm>
#include <utility>

namespace Clavix::Surface {

namespace {

[[nodiscard]] auto MakeBlank(const Style& style) -> Cell {
    return Cell{.text = " ", .width = 1, .style = style};
}

void AppendAttributeParams(std::string& params, const Style& style) {
    const auto add = [&params](std::string_view value) {
        if (!params.empty()) {
            params += ';';
        }
        params += value;
    };

    if (style.Has(TextAttribute::Bold)) {
        add("1");
    }
    if (style.Has(TextAttribute::Dim)) {
        add("2");
    }
    if (style.Has(TextAttribute::Italic)) {
        add("3");
    }
    if (style.Has(TextAttribute::Underline)) {
        add("4");
    }
    if (style.Has(TextAttribute::Blink)) {
        add("5");
    }
    if (style.Has(TextAttribute::Reverse)) {
        add("7");
    }
    if (style.Has(TextAttribute::Strikethrough)) {
        add("9");
    }
    if (!style.foreground.isDefault) {
        add("38;2;" + std::to_string(style.foreground.red) + ';' +
            std::to_string(style.foreground.green) + ';' +
            std::to_string(style.foreground.blue));
    }
    if (!style.background.isDefault) {
        add("48;2;" + std::to_string(style.background.red) + ';' +
            std::to_string(style.background.green) + ';' +
            std::to_string(style.background.blue));
    }
}

} // namespace

Canvas::Canvas(Size size) {
    Resize(size);
}

auto Canvas::GetSize() const noexcept -> Size {
    return Size{.columns = _columns, .rows = _rows};
}

auto Canvas::GetColumns() const noexcept -> std::size_t {
    return _columns;
}

auto Canvas::GetRows() const noexcept -> std::size_t {
    return _rows;
}

void Canvas::Resize(Size size) {
    _columns = size.columns;
    _rows = size.rows;

    const auto count = _columns * _rows;
    _cells.assign(count, Cell{});
    _presented.assign(count, Cell{});

    _cursor = Point{};
    _cursorVisible = false;
    Invalidate();
}

void Canvas::Clear(Style style) {
    std::fill(_cells.begin(), _cells.end(), MakeBlank(style));
    Invalidate();
}

void Canvas::Reset(Style style) {
    std::fill(_cells.begin(), _cells.end(), MakeBlank(style));
}

void Canvas::FillRect(Rect area, std::string_view text, Style style) {
    if (_cells.empty() || area.IsEmpty()) {
        return;
    }

    const auto clipped = area.Intersect(Rect{.column = 0, .row = 0, .width = _columns, .height = _rows});
    if (clipped.IsEmpty()) {
        return;
    }

    // A fill tile is one cell wide by definition; a wide cluster cannot be
    // repeated without straddling cells, so it degrades to a blank.
    Cell tile;
    tile.style = style;
    if (!text.empty()) {
        const auto length = Text::CodepointLength(text, 0);
        if (Text::CodepointWidth(Text::CodepointAt(text, 0)) <= 1) {
            tile.text.assign(text.substr(0, length));
        }
    }

    for (std::size_t row = clipped.row; row < clipped.row + clipped.height; ++row) {
        for (std::size_t column = clipped.column; column < clipped.column + clipped.width;
             ++column) {
            WriteCell(column, row, tile);
        }
    }
}

void Canvas::DrawString(Point origin, std::string_view text, Style style) {
    if (origin.row >= _rows || origin.column >= _columns) {
        return;
    }

    std::size_t column = origin.column;
    std::size_t offset = 0;

    while (offset < text.size() && column < _columns) {
        const auto length = Text::CodepointLength(text, offset);
        if (length == 0) {
            break;
        }

        const auto codepoint = Text::CodepointAt(text, offset);
        const auto width = Text::CodepointWidth(codepoint);

        if (width == 0) {
            // A combining mark belongs to the cluster already drawn, so it is
            // appended instead of occupying a cell of its own.
            if (column > origin.column) {
                AppendToPreviousCluster(column, origin.row, text.substr(offset, length));
            }
            offset += length;
            continue;
        }

        Cell cell;
        cell.text.assign(text.substr(offset, length));
        cell.width = static_cast<std::uint8_t>(width >= 2 ? 2 : 1);
        cell.style = style;

        WriteCell(column, origin.row, std::move(cell));

        column += width >= 2 ? 2 : 1;
        offset += length;
    }
}

void Canvas::DrawString(Point origin, std::u32string_view text, Style style) {
    std::string utf8;
    utf8.reserve(text.size());
    for (const auto codepoint : text) {
        Text::AppendUtf8(utf8, codepoint);
    }
    DrawString(origin, utf8, style);
}

void Canvas::SetCell(Point position, Cell cell) {
    WriteCell(position.column, position.row, std::move(cell));
}

auto Canvas::GetCell(Point position) const noexcept -> const Cell& {
    static const Cell kBlank{};
    if (position.column >= _columns || position.row >= _rows) {
        return kBlank;
    }
    return _cells[Index(position.column, position.row)];
}

void Canvas::SetCursor(Point position, bool visible) {
    const auto column = (position.column < _columns) ? position.column
                                                     : (_columns == 0 ? 0 : _columns - 1);
    const auto row = (position.row < _rows) ? position.row : (_rows == 0 ? 0 : _rows - 1);
    _cursor = Point{.column = column, .row = row};
    _cursorVisible = visible && _columns > 0 && _rows > 0;
}

void Canvas::HideCursor() {
    _cursorVisible = false;
}

auto Canvas::GetCursor() const noexcept -> Point {
    return _cursor;
}

auto Canvas::IsCursorVisible() const noexcept -> bool {
    return _cursorVisible;
}

auto Canvas::GetDamage() const noexcept -> Rect {
    if (_needsFullPresent) {
        return Rect{.column = 0, .row = 0, .width = _columns, .height = _rows};
    }
    return _damage;
}

void Canvas::Invalidate() {
    _damage = Rect{.column = 0, .row = 0, .width = _columns, .height = _rows};
    _needsFullPresent = true;
}

auto Canvas::Present() -> Rect {
    if (_cells.empty()) {
        _damage = Rect{};
        _needsFullPresent = false;
        return Rect{};
    }

    const auto full = Rect{.column = 0, .row = 0, .width = _columns, .height = _rows};
    const auto area = _needsFullPresent ? full : _damage.Intersect(full);

    Rect changed;
    for (std::size_t row = area.row; row < area.row + area.height; ++row) {
        for (std::size_t column = area.column; column < area.column + area.width; ++column) {
            const auto index = Index(column, row);
            if (_needsFullPresent || !(_cells[index] == _presented[index])) {
                _presented[index] = _cells[index];
                changed = changed.Union(
                    Rect{.column = column, .row = row, .width = 1, .height = 1});
            }
        }
    }

    _damage = Rect{};
    _needsFullPresent = false;
    return changed;
}

void Canvas::WriteCell(std::size_t column, std::size_t row, Cell cell) {
    if (column >= _columns || row >= _rows) {
        return;
    }

    if (cell.text.empty()) {
        cell.text = " ";
    }
    if (cell.width == 0) {
        cell.width = 1;
    }

    // Anything already covering this column has to go first.
    BreakCluster(column, row, cell.style);

    if (cell.width >= 2) {
        if (column + 1 >= _columns) {
            // A wide cluster cannot straddle the right edge of the surface.
            cell.text = " ";
            cell.width = 1;
        } else {
            BreakCluster(column + 1, row, cell.style);
        }
    }

    _cells[Index(column, row)] = cell;
    MarkDirty(column, row);

    if (cell.width >= 2) {
        Cell continuation;
        continuation.text.clear();
        continuation.width = 0;
        continuation.style = cell.style;
        _cells[Index(column + 1, row)] = std::move(continuation);
        MarkDirty(column + 1, row);
    }
}

void Canvas::BreakCluster(std::size_t column, std::size_t row, const Style& blank) {
    if (column >= _columns || row >= _rows) {
        return;
    }

    const auto index = Index(column, row);
    const auto width = _cells[index].width;

    if (width == 0) {
        // This is the right half of a wide cluster: blank it and its owner.
        _cells[index] = MakeBlank(blank);
        MarkDirty(column, row);
        if (column > 0) {
            const auto owner = Index(column - 1, row);
            if (_cells[owner].width >= 2) {
                _cells[owner] = MakeBlank(blank);
                MarkDirty(column - 1, row);
            }
        }
        return;
    }

    if (width >= 2) {
        _cells[index] = MakeBlank(blank);
        MarkDirty(column, row);
        if (column + 1 < _columns) {
            _cells[Index(column + 1, row)] = MakeBlank(blank);
            MarkDirty(column + 1, row);
        }
    }
}

void Canvas::AppendToPreviousCluster(std::size_t column, std::size_t row, std::string_view bytes) {
    if (column == 0 || column > _columns || row >= _rows) {
        return;
    }

    std::size_t start = column - 1;
    while (start > 0 && _cells[Index(start, row)].width == 0) {
        --start;
    }

    auto& owner = _cells[Index(start, row)];
    if (owner.width == 0) {
        return;
    }

    owner.text.append(bytes);
    MarkDirty(start, row);
}

void Canvas::MarkDirty(std::size_t column, std::size_t row) {
    if (column >= _columns || row >= _rows) {
        return;
    }
    _damage = _damage.Union(Rect{.column = column, .row = row, .width = 1, .height = 1});
}

auto ToAnsi(const Canvas& canvas) -> std::string {
    std::string out;
    const auto size = canvas.GetSize();

    for (std::size_t row = 0; row < size.rows; ++row) {
        Style current;
        bool styleApplied = false;

        for (std::size_t column = 0; column < size.columns; ++column) {
            const auto& cell = canvas.GetCell(Point{.column = column, .row = row});

            // The right half of a wide cluster is already covered by the glyph
            // the terminal drew for its owner.
            if (cell.width == 0) {
                continue;
            }

            if (!styleApplied || !(cell.style == current)) {
                std::string params;
                AppendAttributeParams(params, cell.style);
                out += "\x1b[0m";
                if (!params.empty()) {
                    out += "\x1b[";
                    out += params;
                    out += 'm';
                }
                current = cell.style;
                styleApplied = true;
            }

            out += cell.text;
        }

        out += "\x1b[0m\n";
    }

    return out;
}

} // namespace Clavix::Surface

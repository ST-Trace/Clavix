#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Clavix::Surface {

/// A 24-bit colour. `isDefault` means "whatever the backend calls default",
/// which is how the editor keeps following the user's terminal theme instead of
/// shipping its own palette.
struct Color {
    std::uint8_t red{0};
    std::uint8_t green{0};
    std::uint8_t blue{0};
    bool isDefault{true};

    [[nodiscard]] static constexpr auto Default() noexcept -> Color { return Color{}; }

    [[nodiscard]] static constexpr auto Rgb(std::uint8_t red, std::uint8_t green,
                                            std::uint8_t blue) noexcept -> Color {
        return Color{.red = red, .green = green, .blue = blue, .isDefault = false};
    }

    friend constexpr bool operator==(const Color&, const Color&) noexcept = default;
};

/// Cell attributes. A `Style` carries a bitmask of these, so one value can be
/// bold+underline at once.
enum class TextAttribute : std::uint8_t {
    Bold = 1U << 0U,
    Dim = 1U << 1U,
    Italic = 1U << 2U,
    Underline = 1U << 3U,
    Blink = 1U << 4U,
    Reverse = 1U << 5U,
    Strikethrough = 1U << 6U,
};

[[nodiscard]] constexpr auto operator|(TextAttribute left, TextAttribute right) noexcept
    -> TextAttribute {
    return static_cast<TextAttribute>(static_cast<std::uint8_t>(left) |
                                      static_cast<std::uint8_t>(right));
}

[[nodiscard]] constexpr auto HasAttribute(TextAttribute flags, TextAttribute flag) noexcept -> bool {
    return (static_cast<std::uint8_t>(flags) & static_cast<std::uint8_t>(flag)) != 0U;
}

struct Style {
    Color foreground{};
    Color background{};
    TextAttribute attributes{TextAttribute{0}};

    [[nodiscard]] static constexpr auto Default() noexcept -> Style { return Style{}; }

    [[nodiscard]] constexpr auto WithForeground(Color value) const noexcept -> Style {
        return Style{.foreground = value, .background = background, .attributes = attributes};
    }

    [[nodiscard]] constexpr auto WithBackground(Color value) const noexcept -> Style {
        return Style{.foreground = foreground, .background = value, .attributes = attributes};
    }

    [[nodiscard]] constexpr auto WithAttribute(TextAttribute value) const noexcept -> Style {
        return Style{.foreground = foreground,
                     .background = background,
                     .attributes = attributes | value};
    }

    [[nodiscard]] constexpr auto Has(TextAttribute value) const noexcept -> bool {
        return HasAttribute(attributes, value);
    }

    friend constexpr bool operator==(const Style&, const Style&) noexcept = default;
};

struct Size {
    std::size_t columns{0};
    std::size_t rows{0};

    friend constexpr bool operator==(const Size&, const Size&) noexcept = default;
};

struct Point {
    std::size_t column{0};
    std::size_t row{0};

    friend constexpr bool operator==(const Point&, const Point&) noexcept = default;
};

/// Half-open rectangle in cells: columns [column, column + width).
struct Rect {
    std::size_t column{0};
    std::size_t row{0};
    std::size_t width{0};
    std::size_t height{0};

    [[nodiscard]] constexpr auto IsEmpty() const noexcept -> bool {
        return width == 0 || height == 0;
    }

    [[nodiscard]] constexpr auto Contains(Point point) const noexcept -> bool {
        return point.column >= column && point.column < column + width && point.row >= row &&
               point.row < row + height;
    }

    [[nodiscard]] constexpr auto Intersect(const Rect& other) const noexcept -> Rect {
        const auto left = column > other.column ? column : other.column;
        const auto top = row > other.row ? row : other.row;
        const auto thisRight = column + width;
        const auto otherRight = other.column + other.width;
        const auto right = thisRight < otherRight ? thisRight : otherRight;
        const auto thisBottom = row + height;
        const auto otherBottom = other.row + other.height;
        const auto bottom = thisBottom < otherBottom ? thisBottom : otherBottom;
        if (left >= right || top >= bottom) {
            return Rect{};
        }
        return Rect{.column = left, .row = top, .width = right - left, .height = bottom - top};
    }

    /// Bounding box of both rectangles; an empty rectangle contributes nothing,
    /// which is what makes it usable as an "accumulated damage" value.
    [[nodiscard]] constexpr auto Union(const Rect& other) const noexcept -> Rect {
        if (IsEmpty()) {
            return other;
        }
        if (other.IsEmpty()) {
            return *this;
        }
        const auto left = column < other.column ? column : other.column;
        const auto top = row < other.row ? row : other.row;
        const auto thisRight = column + width;
        const auto otherRight = other.column + other.width;
        const auto right = thisRight > otherRight ? thisRight : otherRight;
        const auto thisBottom = row + height;
        const auto otherBottom = other.row + other.height;
        const auto bottom = thisBottom > otherBottom ? thisBottom : otherBottom;
        return Rect{.column = left, .row = top, .width = right - left, .height = bottom - top};
    }

    friend constexpr bool operator==(const Rect&, const Rect&) noexcept = default;
};

/// One addressable cell. Text is a UTF-8 cluster rather than a single codepoint
/// so `e` + combining acute and emoji sequences survive the round trip.
struct Cell {
    std::string text{" "};
    /// Display width in columns: 0 marks the right half of a wide cell to the
    /// left, so a wide cluster still owns two cells.
    std::uint8_t width{1};
    Style style{};

    friend bool operator==(const Cell&, const Cell&) = default;
};

/// The drawing surface: a grid of cells with a front and a back buffer.
///
/// The model is deliberately the one a GPU exposes in spirit rather than in
/// hardware: every frame you draw into the back buffer without worrying about
/// what was there before, `Present()` swaps it in and tells you which rectangle
/// actually changed. The backend only has to repaint that rectangle.
///
/// The unit is a cell, not a pixel, because a terminal cannot address anything
/// smaller. A GUI backend maps one cell to a fixed pixel box and still uses the
/// same canvas.
class Canvas {
public:
    Canvas() = default;
    explicit Canvas(Size size);

    [[nodiscard]] auto GetSize() const noexcept -> Size;
    [[nodiscard]] auto GetColumns() const noexcept -> std::size_t;
    [[nodiscard]] auto GetRows() const noexcept -> std::size_t;

    /// Reallocate for a new terminal size. Content is dropped and the whole
    /// surface is marked dirty: a resize always needs a full repaint.
    void Resize(Size size);

    void Clear(Style style = Style::Default());

    /// Blank every cell without forcing a full repaint.
    ///
    /// Clear() invalidates the surface, which is right for the first frame and
    /// after a resize, but wrong for a per-frame redraw: the editor repaints every
    /// cell each frame and relies on Present() to diff it back down to the cells
    /// that really changed.
    void Reset(Style style = Style::Default());

    /// Fill `area` by repeating the first cluster of `text` (a space when empty).
    /// Drawing outside the surface is clipped, never fatal.
    void FillRect(Rect area, std::string_view text, Style style = Style::Default());

    void DrawString(Point origin, std::string_view text, Style style = Style::Default());
    void DrawString(Point origin, std::u32string_view text, Style style = Style::Default());

    /// Write a whole cell, including its width and style.
    void SetCell(Point position, Cell cell);

    [[nodiscard]] auto GetCell(Point position) const noexcept -> const Cell&;

    void SetCursor(Point position, bool visible = true);
    void HideCursor();
    [[nodiscard]] auto GetCursor() const noexcept -> Point;
    [[nodiscard]] auto IsCursorVisible() const noexcept -> bool;

    /// Region that has been written since the last `Present()`.
    [[nodiscard]] auto GetDamage() const noexcept -> Rect;

    /// Force the next `Present()` to report every cell, used after a resize.
    void Invalidate();

    /// Commit the frame. Returns the bounding box of the cells that really
    /// changed, and makes the current content the new front buffer.
    auto Present() -> Rect;

private:
    void WriteCell(std::size_t column, std::size_t row, Cell cell);
    /// Blank every cell of the cluster covering `column` so a wide character can
    /// never leave half of itself behind.
    void BreakCluster(std::size_t column, std::size_t row, const Style& blank);
    void AppendToPreviousCluster(std::size_t column, std::size_t row, std::string_view bytes);
    void MarkDirty(std::size_t column, std::size_t row);

    [[nodiscard]] auto Index(std::size_t column, std::size_t row) const noexcept -> std::size_t {
        return row * _columns + column;
    }

    std::size_t _columns{0};
    std::size_t _rows{0};
    std::vector<Cell> _cells;
    std::vector<Cell> _presented;
    Rect _damage{};
    bool _needsFullPresent{false};
    Point _cursor{};
    bool _cursorVisible{false};
};

/// Debug helper: serialise a canvas into truecolor ANSI escape sequences. The
/// real terminal backend will do the same thing with diffing; this exists so a
/// frame can be inspected and compared in tests.
[[nodiscard]] auto ToAnsi(const Canvas& canvas) -> std::string;

} // namespace Clavix::Surface

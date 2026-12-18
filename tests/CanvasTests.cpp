#include "Support.hpp"

#include <doctest.h>

#include "clavix/surface/Canvas.hpp"
#include "clavix/text/Utf8.hpp"

#include <format>
#include <string>

namespace Clavix::Tests {

TEST_SUITE("canvas") {
TEST_CASE("surface cell grid") {
    using Surface::Canvas;
    using Surface::Color;
    using Surface::Point;
    using Surface::Rect;
    using Surface::Size;
    using Surface::Style;

    CheckList checks;
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    const auto plain = Style::Default();

    Canvas canvas{Size{.columns = 12, .rows = 4}};
    canvas.Clear();
    (void)canvas.Present();

    canvas.DrawString(Point{.column = 0, .row = 0}, "abc", plain);
    expect("canvas: draws text into cells",
           canvas.GetCell(Point{.column = 2, .row = 0}).text == "c",
           canvas.GetCell(Point{.column = 2, .row = 0}).text);

    canvas.DrawString(Point{.column = 0, .row = 1}, "世界", plain);
    const auto wide = canvas.GetCell(Point{.column = 0, .row = 1});
    const auto tail = canvas.GetCell(Point{.column = 1, .row = 1});
    expect("canvas: a wide cluster owns two cells",
           wide.width == 2 && wide.text == "世" && tail.width == 0 && tail.text.empty(),
           std::format("width={} tail={}", wide.width, tail.width));

    canvas.DrawString(Point{.column = 1, .row = 1}, "x", plain);
    expect("canvas: overwriting half a wide cluster blanks the whole glyph",
           canvas.GetCell(Point{.column = 0, .row = 1}).text == " " &&
               canvas.GetCell(Point{.column = 1, .row = 1}).text == "x",
           canvas.GetCell(Point{.column = 0, .row = 1}).text);

    canvas.DrawString(Point{.column = 11, .row = 2}, "界", plain);
    expect("canvas: a wide cluster at the last column degrades to a space",
           canvas.GetCell(Point{.column = 11, .row = 2}).width == 1 &&
               canvas.GetCell(Point{.column = 11, .row = 2}).text == " ",
           canvas.GetCell(Point{.column = 11, .row = 2}).text);

    canvas.DrawString(Point{.column = 10, .row = 3}, "abcdef", plain);
    expect("canvas: drawing is clipped at the surface edge",
           canvas.GetCell(Point{.column = 10, .row = 3}).text == "a" &&
               canvas.GetCell(Point{.column = 11, .row = 3}).text == "b",
           canvas.GetCell(Point{.column = 11, .row = 3}).text);

    canvas.DrawString(Point{.column = 0, .row = 2}, "R",
                    Style::Default().WithForeground(Color::Rgb(255, 0, 0)));
    expect("canvas: a cell keeps its foreground colour",
           canvas.GetCell(Point{.column = 0, .row = 2}).style.foreground ==
               Color::Rgb(255, 0, 0),
           canvas.GetCell(Point{.column = 0, .row = 2}).text);

    Canvas accents{Size{.columns = 4, .rows = 1}};
    accents.DrawString(Point{.column = 0, .row = 0}, "e\xCC\x81", plain);
    expect("canvas: a combining mark joins the previous cluster",
           accents.GetCell(Point{.column = 0, .row = 0}).text.size() == 3 &&
               accents.GetCell(Point{.column = 1, .row = 0}).text == " ",
           std::format("{} bytes", accents.GetCell(Point{.column = 0, .row = 0}).text.size()));

    expect("canvas: display width counts a wide cluster as two columns",
           Text::DisplayWidth("世界") == 4 && Text::DisplayWidth("abc") == 3,
           std::format("{} / {}", Text::DisplayWidth("世界"), Text::DisplayWidth("abc")));

    Canvas frame{Size{.columns = 6, .rows = 2}};
    frame.Clear();
    (void)frame.Present();
    frame.DrawString(Point{.column = 2, .row = 1}, "z", plain);
    const auto damage = frame.Present();
    expect("canvas: present reports only what changed",
           damage == Rect{.column = 2, .row = 1, .width = 1, .height = 1},
           std::format("{}x{} at {},{}", damage.width, damage.height, damage.column, damage.row));
    expect("canvas: a second present with no edits is empty", frame.Present().IsEmpty(),
           "expected no damage");

    Canvas resized{Size{.columns = 3, .rows = 1}};
    resized.DrawString(Point{.column = 0, .row = 0}, "abc", plain);
    (void)resized.Present();
    resized.Resize(Size{.columns = 3, .rows = 2});
    const auto afterResize = resized.Present();
    expect("canvas: resize invalidates the whole surface",
           afterResize == Rect{.column = 0, .row = 0, .width = 3, .height = 2},
           std::format("{}x{}", afterResize.width, afterResize.height));

    Verify(checks);
}
}
} // namespace Clavix::Tests

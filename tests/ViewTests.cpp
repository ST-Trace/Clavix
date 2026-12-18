#include "Support.hpp"

#include <doctest.h>

#include "clavix/core/Renderer.hpp"

#include <format>
#include <string>

namespace Clavix::Tests {

namespace {

void RunViewChecks(Async::Runtime& runtime, CheckList& checks) {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    Core::Session session{runtime, {}};
    std::string document;
    for (std::size_t line = 0; line < 100; ++line) {
        if (line > 0) {
            document += '\n';
        }
        document += std::format("line{}", line);
    }
    session.SetText(document);

    int notifications = 0;
    session.SetViewSink([&notifications] { ++notifications; });
    session.SetViewport(5, 20);
    expect("view: SetViewport does not publish a snapshot", notifications == 0,
           std::format("notifications={}", notifications));
    session.Publish();
    expect("view: Publish notifies without carrying a snapshot", notifications == 1,
           std::format("notifications={}", notifications));

    auto snapshot = session.Snapshot();
    expect("view: snapshot carries only the visible window",
           snapshot.lineCount == 100 && snapshot.visibleLines.size() == 5 &&
               snapshot.visibleLines.front() == "line0" &&
               snapshot.visibleLines.back() == "line4",
           std::format("lines={} first='{}'", snapshot.visibleLines.size(),
                       snapshot.visibleLines.empty() ? "" : snapshot.visibleLines.front()));

    session.MoveCursor(50, 0);
    session.SetViewport(5, 20);
    snapshot = session.Snapshot();
    expect("view: snapshot window follows the scroll origin",
           snapshot.firstRow == 46 && snapshot.visibleLines.size() == 5 &&
               snapshot.visibleLines.front() == "line46" &&
               snapshot.visibleLines.back() == "line50",
           std::format("firstRow={} first='{}' last='{}'", snapshot.firstRow,
                       snapshot.visibleLines.empty() ? "" : snapshot.visibleLines.front(),
                       snapshot.visibleLines.empty() ? "" : snapshot.visibleLines.back()));

    Core::Renderer renderer;
    Core::RenderOptions numbered{};
    numbered.lineNumbers = true;
    renderer.SetOptions(numbered);
    const auto textArea = renderer.TextViewport(Surface::Size{.columns = 40, .rows = 7}, 100);
    Core::RenderOptions plain = numbered;
    plain.lineNumbers = false;
    renderer.SetOptions(plain);
    const auto fullArea = renderer.TextViewport(Surface::Size{.columns = 40, .rows = 7}, 100);
    expect("renderer: TextViewport removes the gutter and bottom rows",
           textArea.columns == 36 && textArea.rows == 5 && fullArea.columns == 40 &&
               fullArea.rows == 5,
           std::format("withGutter={}x{} without={}x{}", textArea.columns, textArea.rows,
                       fullArea.columns, fullArea.rows));

    renderer.SetOptions(numbered);
    const auto damage = renderer.Render(snapshot, Surface::Size{.columns = 40, .rows = 7});
    std::string firstText;
    for (std::size_t column = 4; column < 10; ++column) {
        firstText +=
            renderer.Canvas().GetCell(Surface::Point{.column = column, .row = 0}).text;
    }
    std::string lastText;
    for (std::size_t column = 4; column < 10; ++column) {
        lastText +=
            renderer.Canvas().GetCell(Surface::Point{.column = column, .row = 4}).text;
    }
    expect("view: the renderer draws lines straight from the window",
           !damage.IsEmpty() && firstText == "line46" && lastText == "line50",
           std::format("first='{}' last='{}'", firstText, lastText));
}

} // namespace

TEST_SUITE("view") {
TEST_CASE("renderer reads only the visible window") {
    Async::Runtime runtime;
    CheckList checks;
    RunViewChecks(runtime, checks);
    Verify(checks);
}
}
} // namespace Clavix::Tests

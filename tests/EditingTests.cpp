#include "Support.hpp"

#include <doctest.h>

#include "clavix/async/FileIO.hpp"
#include "clavix/core/Command.hpp"
#include "clavix/platform/Clipboard.hpp"

#include <filesystem>
#include <format>
#include <string>
#include <system_error>

namespace Clavix::Tests {

namespace {

// Editing checks: drive the core exactly like the UI does, without a terminal.
auto RunEditingChecks(Async::Runtime& runtime, Core::Session& session, CheckList& checks)
    -> asio::awaitable<void> {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    session.SetText("");

    TypeText(session, U"i");
    TypeText(session, U"héllo 世界");
    Press(session, Core::Key::Enter);
    TypeText(session, U"second");
    Press(session, Core::Key::Escape);
    expect("insert: text, UTF-8 and a new line", session.Text() == "héllo 世界\nsecond",
           session.Text());

    TypeText(session, U"x");
    expect("normal: x deletes the character under the cursor",
           session.Text() == "héllo 世界\nsecon", session.Text());

    TypeText(session, U"dd");
    expect("normal: dd deletes the current line", session.Text() == "héllo 世界", session.Text());

    TypeText(session, U"o");
    TypeText(session, U"third");
    Press(session, Core::Key::Escape);
    expect("normal: o opens a line below and enters insert",
           session.Text() == "héllo 世界\nthird", session.Text());

    TypeText(session, U"A");
    Press(session, Core::Key::Backspace);
    TypeText(session, U"d");
    Press(session, Core::Key::Escape);
    expect("insert: backspace trims one codepoint", session.Text() == "héllo 世界\nthird",
           session.Text());

    TypeText(session, U"G");
    const bool onLastLine = session.Snapshot().cursor.row == 1U;
    TypeText(session, U"gg");
    const bool onFirstLine = session.Snapshot().cursor.row == 0U;
    expect("normal: G / gg jump to the last / first line", onLastLine && onFirstLine,
           std::format("last={} first={}", onLastLine, onFirstLine));

    // Word motions and counts.
    session.SetText("one two three\nfour five");
    TypeText(session, U"w");
    {
        const auto cursor = session.Snapshot().cursor;
        expect("normal: w jumps to the next word", cursor.row == 0 && cursor.column == 4,
               std::format("row={} column={}", cursor.row + 1, cursor.column + 1));
    }

    TypeText(session, U"dw");
    expect("normal: dw deletes through the next word", session.Text() == "one three\nfour five",
           session.Text());

    session.SetText("l1\nl2\nl3\nl4");
    TypeText(session, U"3dd");
    expect("normal: 3dd deletes three lines", session.Text() == "l4", session.Text());

    // Visual selection: the anchor is set on entry, the cursor drives the edge.
    session.SetText("abcdef");
    TypeText(session, U"vll");
    const auto selectionState = session.Snapshot();
    const bool selecting = selectionState.hasSelection && !selectionState.selectionLinewise &&
                           selectionState.selectionBegin.row == 0 &&
                           selectionState.selectionBegin.column == 0 &&
                           selectionState.selectionEnd.row == 0 &&
                           selectionState.selectionEnd.column == 2;
    TypeText(session, U"d");
    expect("visual: v + ll + d deletes the selection", selecting && session.Text() == "def",
           session.Text());

    session.SetText("alpha\nbeta");
    TypeText(session, U"yy");
    TypeText(session, U"p");
    expect("normal: yy + p duplicates the current line", session.Text() == "alpha\nalpha\nbeta",
           session.Text());

    // Tabs stay real characters in the buffer; only the renderer expands them.
    session.SetText("");
    TypeText(session, U"i");
    Press(session, Core::Key::Tab);
    TypeText(session, U"x");
    Press(session, Core::Key::Escape);
    expect("insert: Tab stores a real tab character", session.Text() == "\tx", session.Text());

    // Clipboard: Ctrl-C / Ctrl-V round-trip through the system clipboard, so the
    // probe saves and restores whatever the user had on it.
    const auto previousClipboard = Platform::ReadClipboardText();

    const bool stored = Platform::WriteClipboardText("clavix clipboard probe");
    expect("clipboard: UTF-8 round-trip through the system clipboard",
           stored && Platform::ReadClipboardText() == "clavix clipboard probe",
           Platform::ReadClipboardText());

    session.SetText("");
    TypeText(session, U"i");
    Press(session, Core::Key::Paste);
    Press(session, Core::Key::Escape);
    expect("clipboard: Ctrl-V pastes into insert mode",
           session.Text() == "clavix clipboard probe", session.Text());

    session.SetText("abcdef");
    TypeText(session, U"llvl");
    Press(session, Core::Key::Paste);
    expect("clipboard: Ctrl-V replaces the visual selection",
           session.Text() == "abclavix clipboard probeef", session.Text());

    session.SetText("copy this line");
    Press(session, Core::Key::Copy);
    expect("clipboard: Ctrl-C copies the current line",
           Platform::ReadClipboardText() == "copy this line\n", Platform::ReadClipboardText());

    // Put the user's own clipboard content back; the probe is over.
    (void)Platform::WriteClipboardText(previousClipboard);

    // Command line: refusal on a modified buffer, then a clean quit.
    bool quitRequested = false;
    session.SetQuitHandler([&quitRequested] { quitRequested = true; });

    TypeText(session, U"i");
    TypeText(session, U"dirty");
    Press(session, Core::Key::Escape);

    RunCommand(session, ":q");
    expect("command: :q refuses to quit a modified buffer",
           !quitRequested && session.Snapshot().status.starts_with("E37"),
           session.Snapshot().status);

    RunCommand(session, ":wq");
    expect("command: :wq without a file name reports E32",
           !quitRequested && session.Snapshot().status.starts_with("E32"),
           session.Snapshot().status);

    const auto quit = Core::ParseCommand("q");
    const auto writeQuit = Core::ParseCommand("wq");
    const auto force = Core::ParseCommand("q!");
    const auto bogus = Core::ParseCommand("frobnicate");
    expect("command: parser maps q/wq/q! and rejects unknown words",
           quit.kind == Core::CommandKind::Quit && writeQuit.kind == Core::CommandKind::WriteQuit &&
               force.kind == Core::CommandKind::ForceQuit && !bogus.error.empty(),
           std::format("q={} wq={} q!={} bogus='{}'", static_cast<int>(quit.kind),
                       static_cast<int>(writeQuit.kind), static_cast<int>(force.kind),
                       bogus.error));

    session.SetText("clean");
    RunCommand(session, ":q");
    expect("command: :q quits a clean buffer", quitRequested, "quit handler not called");

    // End to end: `:wq` must write through asio, then quit.
    const auto tempPath = std::filesystem::temp_directory_path() / "clavix-test-edit.txt";
    std::error_code removeError;
    std::filesystem::remove(tempPath, removeError);

    {
        bool quitAfterWrite = false;
        Core::Session writer{runtime, tempPath};
        writer.SetQuitHandler([&quitAfterWrite] { quitAfterWrite = true; });

        co_await writer.OpenFile();
        TypeText(writer, U"i");
        TypeText(writer, U"written by clavix");
        Press(writer, Core::Key::Escape);
        RunCommand(writer, ":wq");

        // The quit handler is the last thing the save coroutine does, so once it
        // fires the write is finished and the coroutine has returned.
        const bool finished = co_await WaitFor([&quitAfterWrite] { return quitAfterWrite; });
        std::string written;
        if (finished) {
            written = co_await Async::ReadTextFile(tempPath.string());
        }
        expect("command: :wq writes the file through asio and quits",
               finished && written == "written by clavix", written);

        std::filesystem::remove(tempPath, removeError);
    }

    co_return;
}

} // namespace

TEST_SUITE("editing") {
TEST_CASE("normal, insert and visual editing") {
    Async::Runtime runtime;
    Core::Session session{runtime, {}};
    CheckList checks;
    runtime.AwaitSync(RunEditingChecks(runtime, session, checks));
    Verify(checks);
}
}
} // namespace Clavix::Tests

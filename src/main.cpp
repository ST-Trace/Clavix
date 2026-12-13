#include "clavix/Version.hpp"
#include "clavix/async/FileIO.hpp"
#include "clavix/async/Runtime.hpp"
#include "clavix/config/Config.hpp"
#include "clavix/core/Command.hpp"
#include "clavix/core/History.hpp"
#include "clavix/core/Renderer.hpp"
#include "clavix/core/Session.hpp"
#include "clavix/core/View.hpp"
#include "clavix/lsp/Protocol.hpp"
#include "clavix/ops/Registry.hpp"
#include "clavix/platform/Clipboard.hpp"
#include "clavix/platform/Log.hpp"
#include "clavix/protocol/Endpoint.hpp"
#include "clavix/script/Control.hpp"
#include "clavix/script/ScriptRuntime.hpp"
#include "clavix/server/Server.hpp"
#include "clavix/surface/Canvas.hpp"
#include "clavix/text/Utf8.hpp"
#include "clavix/ui/App.hpp"

#include <quill/Frontend.h>
#include <quill/LogMacros.h>

#include <array>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace Clavix;

struct CliOptions {
    std::filesystem::path file;
    std::filesystem::path config;
    bool showHelp{false};
    bool showVersion{false};
    bool showEngines{false};
    bool selfTest{false};
    bool canvasDemo{false};
};

void PrintUsage() {
    std::println("usage: Clavix [options] [file]");
    std::println();
    std::println("options:");
    std::println("  -h, --help         show this help and exit");
    std::println("  -v, --version      show version information and exit");
    std::println("  -e, --engines      list embedded scripting engines and exit");
    std::println("      --selftest     run the startup self test without the TUI");
    std::println("      --canvas-demo  draw one frame into a canvas and dump it as ANSI");
    std::println("  -c, --config PATH  read settings from PATH (JSON)");
}

auto ParseCli(int argc, char** argv) -> CliOptions {
    CliOptions options;

    for (int index = 1; index < argc; ++index) {
        const std::string_view argument{argv[index]};

        if (argument == "-h" || argument == "--help") {
            options.showHelp = true;
        } else if (argument == "-v" || argument == "--version") {
            options.showVersion = true;
        } else if (argument == "-e" || argument == "--engines") {
            options.showEngines = true;
        } else if (argument == "--selftest") {
            options.selfTest = true;
        } else if (argument == "--canvas-demo") {
            options.canvasDemo = true;
        } else if (argument == "-c" || argument == "--config") {
            if (index + 1 >= argc) {
                throw std::invalid_argument("--config expects a path");
            }
            options.config = argv[++index];
        } else if (!argument.empty() && argument.front() == '-') {
            throw std::invalid_argument(std::format("unknown option: {}", argument));
        } else {
            options.file = argument;
        }
    }

    return options;
}

void PrintEngines(const std::vector<Script::EngineInfo>& engines) {
    std::println("embedded scripting engines:");
    for (const auto& engine : engines) {
        std::println("  {:<10} {:<12} {}", engine.name,
                     engine.available ? "available" : "unavailable", engine.version);
    }
}

/// Exercises the op layer through its coroutine interface -- exactly the way a
/// script runtime will call it.
auto ExerciseOps(Ops::OpRegistry& registry, Core::Session& session) -> asio::awaitable<std::string> {
    Ops::OpContext context{session};

    const std::array<std::string, 1> text{std::string{"alpha\nbeta\ngamma"}};
    if (const auto result = co_await registry.Invoke(context, "editor.replace_all", text);
        !result.ok) {
        co_return result.error;
    }

    const auto readBack = co_await registry.Invoke(context, "editor.text", {});
    if (!readBack.ok) {
        co_return readBack.error;
    }

    co_return readBack.value;
}

// ---------------------------------------------------------------------------
// Editing checks: drive the core exactly like the UI does, without a terminal.
// ---------------------------------------------------------------------------

void Press(Core::Session& session, Core::Key kind) {
    session.Dispatch(Core::InputEvent{.kind = kind});
}

void TypeText(Core::Session& session, std::u32string_view text) {
    for (const auto codepoint : text) {
        Core::InputEvent event{.kind = Core::Key::Character};
        event.text.push_back(codepoint);
        session.Dispatch(event);
    }
}

/// Type a `:` command and press enter.
void RunCommand(Core::Session& session, std::string_view command) {
    TypeText(session, Text::DecodeUtf8(command));
    Press(session, Core::Key::Enter);
}

/// Poll a condition on the strand, yielding so detached coroutines can run.
auto WaitFor(const std::function<bool()>& predicate) -> asio::awaitable<bool> {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            co_return true;
        }
        asio::steady_timer timer{co_await asio::this_coro::executor, std::chrono::milliseconds(5)};
        co_await timer.async_wait(asio::use_awaitable);
    }
    co_return predicate();
}

auto RunEditingChecks(Async::Runtime& runtime, Core::Session& session) -> asio::awaitable<int> {
    int failures = 0;

    auto expect = [&failures](std::string_view label, bool passed, const std::string& actual) {
        if (passed) {
            std::println("  [ok]   {}", label);
        } else {
            std::println("  [FAIL] {} (got '{}')", label, actual);
            ++failures;
        }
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
    const auto tempPath = std::filesystem::temp_directory_path() / "clavix-selftest-edit.txt";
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

    co_return failures;
}

// ---------------------------------------------------------------------------
// Canvas: one frame drawn with no terminal attached, plus the invariants the
// front-end will rely on.
// ---------------------------------------------------------------------------

void PrintCanvasDemo() {
    using Surface::Canvas;
    using Surface::Color;
    using Surface::Point;
    using Surface::Rect;
    using Surface::Size;
    using Surface::Style;
    using Surface::TextAttribute;

    constexpr std::size_t kWidth = 60;
    constexpr std::size_t kHeight = 14;

    const auto background = Color::Rgb(20, 22, 28);
    const auto ink = Color::Rgb(214, 220, 230);
    const auto muted = Color::Rgb(120, 130, 148);
    const auto accent = Color::Rgb(120, 205, 220);

    Canvas canvas{Size{.columns = kWidth, .rows = kHeight}};
    canvas.Clear(Style::Default().WithBackground(background));

    const auto barStyle = Style::Default()
                              .WithForeground(Color::Rgb(244, 248, 255))
                              .WithBackground(Color::Rgb(56, 70, 122))
                              .WithAttribute(TextAttribute::Bold);
    canvas.FillRect(Rect{.column = 0, .row = 0, .width = kWidth, .height = 1}, " ", barStyle);
    canvas.DrawString(Point{.column = 2, .row = 0}, "clavix  ·  canvas", barStyle);

    const auto frameStyle = Style::Default().WithForeground(Color::Rgb(74, 86, 108));
    canvas.FillRect(Rect{.column = 1, .row = 2, .width = kWidth - 2, .height = 1}, "─",
                    frameStyle);
    canvas.FillRect(Rect{.column = 1, .row = kHeight - 3, .width = kWidth - 2, .height = 1},
                    "─", frameStyle);
    for (std::size_t row = 3; row < kHeight - 3; ++row) {
        canvas.FillRect(Rect{.column = 1, .row = row, .width = 1, .height = 1}, "│", frameStyle);
        canvas.FillRect(Rect{.column = kWidth - 2, .row = row, .width = 1, .height = 1}, "│",
                        frameStyle);
    }
    canvas.DrawString(Point{.column = 1, .row = 2}, "┌", frameStyle);
    canvas.DrawString(Point{.column = kWidth - 2, .row = 2}, "┐", frameStyle);
    canvas.DrawString(Point{.column = 1, .row = kHeight - 3}, "└", frameStyle);
    canvas.DrawString(Point{.column = kWidth - 2, .row = kHeight - 3}, "┘", frameStyle);

    canvas.DrawString(Point{.column = 4, .row = 4}, "一个格子 = 一个可寻址单元",
                    Style::Default().WithForeground(ink));
    canvas.DrawString(Point{.column = 4, .row = 5}, "宽字符占两格：世界 · 编辑器 · 对齐",
                    Style::Default().WithForeground(accent));
    canvas.DrawString(Point{.column = 4, .row = 6}, "组合重音 e + ́  ·  制表符在排版层展开",
                    Style::Default().WithForeground(ink));

    const auto swatch = [&canvas](std::size_t column, Color color) {
        canvas.FillRect(Rect{.column = column, .row = 8, .width = 8, .height = 1}, " ",
                        Style::Default().WithBackground(color));
    };
    swatch(4, Color::Rgb(214, 88, 96));
    swatch(13, Color::Rgb(226, 170, 72));
    swatch(22, Color::Rgb(104, 186, 128));
    swatch(31, Color::Rgb(96, 148, 224));
    canvas.DrawString(Point{.column = 41, .row = 8}, "前景 / 背景色",
                    Style::Default().WithForeground(muted));

    const auto statusStyle = Style::Default()
                                 .WithForeground(Color::Rgb(226, 232, 240))
                                 .WithBackground(Color::Rgb(38, 44, 58));
    canvas.FillRect(Rect{.column = 0, .row = kHeight - 1, .width = kWidth, .height = 1}, " ",
                    statusStyle);
    canvas.DrawString(Point{.column = 1, .row = kHeight - 1}, " NORMAL ",
                    statusStyle.WithAttribute(TextAttribute::Reverse));
    canvas.DrawString(Point{.column = 9, .row = kHeight - 1}, "canvas-demo", statusStyle);
    canvas.DrawString(Point{.column = kWidth - 14, .row = kHeight - 1}, "1:1  ─  60x14 ", statusStyle);

    canvas.SetCursor(Point{.column = 6, .row = 6});

    const auto changed = canvas.Present();
    std::print("{}", ToAnsi(canvas));
    std::println("canvas: {}x{} cells, first frame damage {}x{} at ({},{}), cursor at {},{}",
                 kWidth, kHeight, changed.width, changed.height, changed.column, changed.row,
                 canvas.GetCursor().column, canvas.GetCursor().row);
}

auto RunCanvasChecks() -> int {
    using Surface::Canvas;
    using Surface::Color;
    using Surface::Point;
    using Surface::Rect;
    using Surface::Size;
    using Surface::Style;

    int failures = 0;

    auto expect = [&failures](std::string_view label, bool passed, const std::string& actual) {
        if (passed) {
            std::println("  [ok]   {}", label);
        } else {
            std::println("  [FAIL] {} (got '{}')", label, actual);
            ++failures;
        }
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

    return failures;
}

/// Wire a session to an operation tree exactly the way the back-end does, minus
/// the coroutines. Used by the self test so undo is exercised through the real
/// key path instead of a private back door.
void AttachHistory(Core::Session& session, Core::History& history) {
    session.SetEditSink([&history](std::string label, std::vector<Core::LineEdit> edits,
                                   Core::CursorPosition before, Core::CursorPosition after,
                                   bool merge) {
        history.Push(std::move(label), std::move(edits), before, after, merge);
    });

    session.SetUndoHandler([&history, &session](bool redo) -> bool {
        auto moved = redo ? history.Redo(session.Document()) : history.Undo(session.Document());
        if (!moved) {
            return false;
        }
        session.RestoreCursor(*moved);
        return true;
    });
}

/// The operation tree: undo, redo and the branch a redo must not lose.
///
/// Runs on its own session: the editing checks above end by quitting, and a quit
/// session ignores every later event.
auto RunHistoryChecks(Async::Runtime& runtime) -> int {
    int failures = 0;

    Core::Session session{runtime, {}};

    auto expect = [&failures](std::string_view label, bool passed, const std::string& actual) {
        if (passed) {
            std::println("  [ok]   {}", label);
        } else {
            std::println("  [FAIL] {} (got '{}')", label, actual);
            ++failures;
        }
    };

    Core::History history;
    AttachHistory(session, history);

    // One insert-mode session is one undo step.
    session.SetText("alpha");
    history.Reset();
    TypeText(session, U"i");
    TypeText(session, U"XYZ");
    Press(session, Core::Key::Escape);
    expect("history: typing in insert mode is one node",
           history.NodeCount() == 1 && session.Text() == "XYZalpha",
           std::format("nodes={} text={}", history.NodeCount(), session.Text()));

    TypeText(session, U"u");
    expect("history: u removes the whole insert block", session.Text() == "alpha", session.Text());

    TypeText(session, U"\x12");
    expect("history: Ctrl-R restores it", session.Text() == "XYZalpha", session.Text());

    // Branches: undo, edit elsewhere, and the abandoned future must survive.
    session.SetText("one");
    history.Reset();
    TypeText(session, U"i");
    TypeText(session, U"A");
    Press(session, Core::Key::Escape);
    TypeText(session, U"i");
    TypeText(session, U"B");
    Press(session, Core::Key::Escape);
    const auto bothEdits = session.Text();

    TypeText(session, U"u");
    const auto afterUndo = session.Text();
    TypeText(session, U"i");
    TypeText(session, U"C");
    Press(session, Core::Key::Escape);
    const auto branched = session.Text();

    const auto nodes = history.NodeCount();
    const auto branches = history.BranchCount();

    TypeText(session, U"u");
    const auto backToFork = session.Text();
    TypeText(session, U"\x12");
    const auto redone = session.Text();

    expect("history: undoing then editing forks the tree",
           bothEdits == "BAone" && afterUndo == "Aone" && branched == "CAone" && nodes == 3 &&
               branches == 1,
           std::format("both={} undo={} branch={} nodes={} branches={}", bothEdits, afterUndo,
                       branched, nodes, branches));

    expect("history: redo follows the newest branch, not the abandoned one",
           backToFork == "Aone" && redone == "CAone",
           std::format("fork={} redone={}", backToFork, redone));

    // Undo past the root is a no-op that reports itself honestly.
    while (history.CanUndo()) {
        TypeText(session, U"u");
    }
    TypeText(session, U"u");
    expect("history: undo stops at the root", !history.CanUndo() && history.Depth() == 0,
           std::format("depth={}", history.Depth()));

    session.SetEditSink({});
    session.SetUndoHandler({});
    return failures;
}

// ---------------------------------------------------------------------------
// Command layer: drive the back-end through the endpoint the way a front-end
// does, and rebuild the screen from the frames it publishes.
// ---------------------------------------------------------------------------

/// A dumb front-end: apply damage frames to a grid of characters so assertions can
/// read what a user would see. ASCII only -- wide clusters occupy one slot here,
/// which is enough to check layout, not glyph shaping.
struct ScreenMirror {
    std::size_t columns{0};
    std::size_t rows{0};
    std::vector<std::string> lines;

    void Resize(Surface::Size size) {
        columns = size.columns;
        rows = size.rows;
        lines.assign(rows, std::string(columns, ' '));
    }

    void Apply(const Protocol::Frame& frame) {
        if (lines.empty() || frame.size.columns != columns || frame.size.rows != rows) {
            Resize(frame.size);
        }

        for (const auto& row : frame.rows) {
            for (std::size_t index = 0; index < row.cells.size(); ++index) {
                const auto column = static_cast<std::size_t>(row.column) + index;
                if (row.row >= rows || column >= columns) {
                    continue;
                }
                const auto& cell = row.cells[index];
                if (cell.width == 0) {
                    continue;
                }
                lines[row.row][column] = cell.text.empty() ? ' ' : cell.text.front();
            }
        }
    }

    [[nodiscard]] auto Line(std::size_t index) const -> std::string {
        if (index >= lines.size()) {
            return {};
        }
        auto text = lines[index];
        while (!text.empty() && text.back() == ' ') {
            text.pop_back();
        }
        return text;
    }
};

auto WaitForFrame(Protocol::Endpoint& endpoint, std::uint32_t minimumSequence)
    -> asio::awaitable<std::optional<Protocol::Frame>> {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto frame = endpoint.TakeFrame();
            frame && frame->sequence >= minimumSequence) {
            co_return frame;
        }
        asio::steady_timer timer{co_await asio::this_coro::executor,
                                 std::chrono::milliseconds(2)};
        co_await timer.async_wait(asio::use_awaitable);
    }
    co_return std::nullopt;
}

auto RunCommandLayerChecks(Async::Runtime& runtime, Ops::OpRegistry& registry,
                           Script::Control& script) -> int {
    int failures = 0;

    auto expect = [&failures](std::string_view label, bool passed, const std::string& actual) {
        if (passed) {
            std::println("  [ok]   {}", label);
        } else {
            std::println("  [FAIL] {} (got '{}')", label, actual);
            ++failures;
        }
    };

    Core::Session session{runtime, {}};
    Protocol::Endpoint endpoint{runtime.Context().get_executor()};
    Server::Server backend{runtime, endpoint, session, registry, script};
    backend.Start();

    ScreenMirror mirror;
    std::uint32_t seen = 0;
    auto pump = [&](std::uint32_t count) {
        for (std::uint32_t index = 0; index < count; ++index) {
            auto frame = runtime.AwaitSync(WaitForFrame(endpoint, seen + 1U));
            if (!frame) {
                return false;
            }
            seen = frame->sequence;
            mirror.Apply(*frame);
        }
        return true;
    };

    /// Consume frames until what is on screen matches. Frames are coalesced on
    /// purpose, so counting them would test the timer instead of the pipeline.
    auto pumpUntil = [&](const std::function<bool()>& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            auto frame = runtime.AwaitSync(WaitForFrame(endpoint, seen + 1U));
            if (!frame) {
                return done();
            }
            seen = frame->sequence;
            mirror.Apply(*frame);
        } while (!done() && std::chrono::steady_clock::now() < deadline);
        return done();
    };

    // Layout is decided by the back-end: the front-end only reports a size.
    endpoint.Send(Protocol::Operation::MakeResize(12, 40, 24));
    const bool sized = pump(1);
    expect("command: a resize yields a full frame sized by the request",
           sized && mirror.columns == 40 && mirror.rows == 12 && !mirror.lines.empty(),
           std::format("{}x{}", mirror.columns, mirror.rows));

    // Typing goes through exactly the same door a remote client would use.
    endpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"i"}));
    endpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"h"}));
    endpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"i"}));

    const bool typed = pumpUntil(
        [&] { return session.Text() == "hi" && mirror.Line(0) == "1 hi"; });
    expect("command: keys typed through the endpoint reach the document",
           typed && mirror.Line(0) == "1 hi" && session.Text() == "hi",
           std::format("line0='{}' text='{}'", mirror.Line(0), session.Text()));

    expect("command: the status row is rendered by the back-end",
           mirror.Line(10).find("INSERT") != std::string::npos,
           mirror.Line(10));

    // Operations are invocable over the same channel: this is the scripting door.
    endpoint.Send(Protocol::Operation::MakeExecute("editor.text", {}));
    const bool executed = pumpUntil([&] { return mirror.Line(11) == "hi"; });
    expect("command: :op executes through the operation registry",
           executed && mirror.Line(11) == "hi", mirror.Line(11));

    endpoint.Send(Protocol::Operation::MakeExecute(std::string{}, {}));
    const bool listed =
        pumpUntil([&] { return mirror.Line(11).find("7 operation(s)") != std::string::npos; });
    expect("command: an empty operation name lists the catalogue",
           listed && mirror.Line(11).find("7 operation(s)") != std::string::npos,
           mirror.Line(11));

    // A frame that only moves the caret still has to arrive.
    const auto before = seen;
    endpoint.Send(Protocol::Operation::MakeSimple(Protocol::OperationKind::Redo));
    expect("command: redo with nothing to redo still publishes a frame",
           pump(1) && seen == before + 1U, std::format("seq {} -> {}", before, seen));

    endpoint.Send(Protocol::Operation::MakeSimple(Protocol::OperationKind::Quit));
    expect("command: quitting closes the endpoint", pump(1) && endpoint.IsClosed(),
           endpoint.IsClosed() ? "closed" : "still open");

    return failures;
}

auto RunSelfTest(Async::Runtime& runtime, Core::Session& session, Ops::OpRegistry& registry,
                 Script::Control& script) -> int {
    int failures = 0;

    PrintEngines(script.Engines());
    for (const auto& engine : script.Engines()) {
        if (!engine.available) {
            std::println("  [FAIL] {} is linked but not usable", engine.name);
            ++failures;
        }
    }
    std::println("script: {} operation(s) bound, engines: {}", script.Bindings().size(),
                 script.Summary());

    const auto settings = Config::DefaultConfig();
    std::string configError;
    if (const auto parsed = Config::ParseJson(Config::SerializeJson(settings), configError)) {
        std::println("config: round-trip ok (tab_width={})", parsed->editor.tabWidth);
    } else {
        std::println("config: [FAIL] {}", configError);
        ++failures;
    }

    const auto initialize = Lsp::MakeInitializeRequest(1, "file:///c%3A/work");
    const auto framed = Lsp::FrameMessage(initialize);
    std::println("lsp: initialize request {} bytes, framed {} bytes", initialize.size(),
                 framed.size());
    if (initialize.empty() || !framed.starts_with("Content-Length:")) {
        std::println("lsp: [FAIL] framing looks wrong");
        ++failures;
    }

    const auto text = runtime.AwaitSync(ExerciseOps(registry, session));
    if (text == "alpha\nbeta\ngamma") {
        std::println("ops: {} operation(s) registered, round-trip ok ({} bytes)", registry.Size(),
                     text.size());
    } else {
        std::println("ops: [FAIL] got unexpected text: {}", text);
        ++failures;
    }

    std::println("canvas:");
    failures += RunCanvasChecks();

    std::println("editing:");
    failures += runtime.AwaitSync(RunEditingChecks(runtime, session));

    std::println("history:");
    failures += RunHistoryChecks(runtime);

    std::println("command layer:");
    failures += RunCommandLayerChecks(runtime, registry, script);

    std::println();
    if (failures == 0) {
        std::println("selftest: OK");
        return 0;
    }
    std::println("selftest: {} failure(s)", failures);
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    CliOptions options;
    try {
        options = ParseCli(argc, argv);
    } catch (const std::invalid_argument& error) {
        std::println(stderr, "{}", error.what());
        return 2;
    }

    if (options.showHelp) {
        PrintUsage();
        return 0;
    }
    if (options.showVersion) {
        std::println("{} {}", kProgramName, kVersion);
        return 0;
    }
    if (options.canvasDemo) {
        PrintCanvasDemo();
        return 0;
    }

    auto engines = Script::ProbeEngines();
    if (options.showEngines) {
        PrintEngines(engines);
        return 0;
    }

    Platform::StartLogging(Platform::DefaultLogPath());

    try {
        // Settings first: the runtime's worker count and the renderer's tab width
        // both come from here, and both have to be known before those objects are
        // constructed.
        auto settings = Config::DefaultConfig();
        if (!options.config.empty()) {
            settings = Config::LoadSync(options.config);
        }

        const auto workers = (settings.runtime.workerThreads > 0)
                                 ? static_cast<std::size_t>(settings.runtime.workerThreads)
                                 : std::size_t{0};
        Async::Runtime runtime{workers};
        LOG_INFO(quill::Frontend::get_logger("clavix"), "workers={} theme={} path={}",
                 runtime.WorkerCount(), settings.editor.theme,
                 Platform::DefaultLogPath().string());

        Core::Session session{runtime, options.file};
        Ops::OpRegistry registry;
        Ops::RegisterBuiltinOps(registry);
        Script::Control script{registry};

        if (options.selfTest) {
            const auto status = RunSelfTest(runtime, session, registry, script);
            runtime.Stop();
            Platform::StopLogging();
            return status;
        }

        if (!options.file.empty()) {
            runtime.AwaitSync(session.OpenFile());
        }

        // The command layer. Today the two halves share a process and the endpoint
        // is a queue; swapping it for a pipe or socket is the only change a remote
        // session needs.
        Protocol::Endpoint endpoint{runtime.Context().get_executor()};
        Server::Server backend{runtime, endpoint, session, registry, script};
        backend.Start();

        Ui::App frontend{endpoint};
        if (!frontend.Run()) {
            std::println(stderr, "fatal: standard input is not a console");
            endpoint.Close();
            runtime.Stop();
            Platform::StopLogging();
            return 1;
        }

        runtime.Stop();
    } catch (const std::exception& error) {
        std::println(stderr, "fatal: {}", error.what());
        Platform::StopLogging();
        return 1;
    }

    Platform::StopLogging();
    return 0;
}

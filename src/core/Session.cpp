#include "clavix/core/Session.hpp"

#include "clavix/async/FileIO.hpp"
#include "clavix/core/Motion.hpp"
#include "clavix/core/TextLayout.hpp"
#include "clavix/text/Utf8.hpp"
#include "clavix/platform/Clipboard.hpp"

#include <algorithm>
#include <exception>
#include <format>
#include <system_error>
#include <utility>
#include <vector>

namespace Clavix::Core {

using namespace Clavix::Text;

namespace {

/// Split text on '\n' and drop a trailing CR, so text arriving from the
/// clipboard or a register can be pasted line by line.
auto SplitLines(const std::string& text) -> std::vector<std::string> {
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (;;) {
        const auto newline = text.find('\n', start);
        const auto end = (newline == std::string::npos) ? text.size() : newline;

        std::string part = text.substr(start, end - start);
        if (!part.empty() && part.back() == '\r') {
            part.pop_back();
        }
        parts.push_back(std::move(part));

        if (newline == std::string::npos) {
            break;
        }
        start = newline + 1;
    }
    return parts;
}

} // namespace

Session::Session(Async::Runtime& runtime, std::filesystem::path file)
    : _runtime(runtime),
      _filePath(std::move(file)) {}

void Session::SetViewSink(ViewSink sink) {
    _viewSink = std::move(sink);
}

void Session::SetQuitHandler(QuitHandler handler) {
    _quitHandler = std::move(handler);
}

void Session::SetEditSink(EditSink sink) {
    _editSink = std::move(sink);
}

void Session::SetUndoHandler(UndoHandler handler) {
    _undoHandler = std::move(handler);
}

void Session::SetOperationInvoker(OperationInvoker invoker) {
    _operationInvoker = std::move(invoker);
}

// ---------------------------------------------------------------------------
// File I/O
// ---------------------------------------------------------------------------

auto Session::OpenFile() -> asio::awaitable<void> {
    if (_filePath.empty()) {
        _status = "E32: No file name";
        Publish();
        co_return;
    }

    std::error_code existsError;

    // Loading a file is not an edit: keep the journal open across the whole load
    // and throw it away, so opening a document never lands in the operation tree.
    _document.BeginEdit();

    if (!std::filesystem::exists(_filePath, existsError)) {
        // Opening a name that does not exist yet is how new files start; it is
        // not an error, `:w` creates it later.
        SetText("");
        _status = std::format("\"{}\" [New]", FileLabel());
        (void)_document.EndEdit();
        Publish();
        co_return;
    }

    try {
        const auto contents = co_await Async::ReadTextFile(_filePath.string());
        SetText(contents);
        _status = std::format("\"{}\" {}L", FileLabel(), _document.LineCount());
    } catch (const std::system_error& error) {
        SetText("");
        _status = std::format("E: read failed: {}", error.what());
    }

    (void)_document.EndEdit();
    Publish();
}

auto Session::WriteTo(std::filesystem::path target) -> asio::awaitable<bool> {
    try {
        co_await Async::WriteTextFile(target.string(), _document.ToText());
        _document.MarkClean();
        _filePath = std::move(target);
        _status = std::format("\"{}\" {}L written", FileLabel(), _document.LineCount());
        Publish();
        co_return true;
    } catch (const std::system_error& error) {
        _status = std::format("E: write failed: {}", error.what());
        Publish();
        co_return false;
    }
}

auto Session::SaveFile() -> asio::awaitable<bool> {
    if (_filePath.empty()) {
        _status = "E32: No file name";
        Publish();
        co_return false;
    }
    co_return co_await WriteTo(_filePath);
}

auto Session::SaveAndMaybeQuit(std::filesystem::path target, bool quitAfter)
    -> asio::awaitable<void> {
    // Publish first so the write confirmation is on screen before the loop
    // tears the terminal down.
    const bool written = co_await WriteTo(std::move(target));
    if (written && quitAfter) {
        RequestQuit(true);
    }
}

void Session::SpawnWrite(std::filesystem::path target, bool quitAfter) {
    if (target.empty()) {
        _status = "E32: No file name";
        Publish();
        return;
    }
    _runtime.Spawn(SaveAndMaybeQuit(std::move(target), quitAfter),
                   [this](std::exception_ptr error) {
                       try {
                           std::rethrow_exception(error);
                       } catch (const std::exception& exception) {
                           _status = std::format("E: {}", exception.what());
                       } catch (...) {
                           _status = "E: unknown error";
                       }
                       Publish();
                   });
}

// ---------------------------------------------------------------------------
// Input dispatch
// ---------------------------------------------------------------------------

void Session::Dispatch(const InputEvent& event) {
    if (_quitting) {
        return;
    }

    // One key press is one node in the operation tree: open a transaction before
    // the state machine runs and close it afterwards, whatever path it took.
    const auto cursorBefore = _cursor;
    const auto label = DescribeKey(event);
    _document.BeginEdit();

    DispatchInner(event);

    CommitEdit(label, cursorBefore);

    ClampCursor();
    EnsureCursorVisible();

    if (!_quitting) {
        Publish();
    }
}

void Session::DispatchInner(const InputEvent& event) {
    // Front-end shortcuts bypass the modal state machine.
    switch (event.kind) {
        case Key::Quit:
            RequestQuit(true);
            return;
        case Key::Save:
            SpawnWrite(_filePath, false);
            return;
        case Key::Undo:
            RequestUndo(false);
            return;
        case Key::Redo:
            RequestUndo(true);
            return;
        case Key::Copy:
            if (_mode != Mode::Command) {
                CopyToClipboard();
            }
            break;
        case Key::Paste:
            // In insert mode the caret is already an insertion point, so the
            // text belongs at the caret; in normal mode `p` pastes after it.
            if (_mode != Mode::Command) {
                PasteFromClipboard(_mode == Mode::Insert);
            }
            break;
        default:
            switch (_mode) {
                case Mode::Normal:
                    HandleNormal(event);
                    break;
                case Mode::Insert:
                    HandleInsert(event);
                    break;
                case Mode::Command:
                    HandleCommand(event);
                    break;
                case Mode::Visual:
                case Mode::VisualLine:
                    HandleVisual(event);
                    break;
            }
            break;
    }
}

void Session::HandleNormal(const InputEvent& event) {
    switch (event.kind) {
        case Key::Character:
            if (!event.text.empty()) {
                HandleNormalCharacter(event.text.front());
            }
            break;
        case Key::Escape:
            _pendingKey = 0;
            _pendingOperator = 0;
            _count = 0;
            break;
        case Key::ArrowUp:
            MoveToMotion(Motion::Up, TakeCount());
            break;
        case Key::ArrowDown:
            MoveToMotion(Motion::Down, TakeCount());
            break;
        case Key::ArrowLeft:
            MoveToMotion(Motion::Left, TakeCount());
            break;
        case Key::ArrowRight:
            MoveToMotion(Motion::Right, TakeCount());
            break;
        case Key::PageUp:
            MoveToMotion(Motion::Up, static_cast<std::size_t>(PageStep()));
            break;
        case Key::PageDown:
            MoveToMotion(Motion::Down, static_cast<std::size_t>(PageStep()));
            break;
        case Key::Home:
            MoveToMotion(Motion::LineStart, 1);
            break;
        case Key::End:
            MoveToMotion(Motion::LineEnd, 1);
            break;
        default:
            break;
    }
}

void Session::HandleNormalCharacter(char32_t character) {
    // `g` prefix: gg, and dgg / ygg.
    if (_pendingKey == U'g') {
        _pendingKey = 0;
        if (character == U'g') {
            const auto count = _operatorCount * TakeCount();
            if (_pendingOperator != 0) {
                const auto operation = _pendingOperator;
                _pendingOperator = 0;
                _operatorCount = 1;
                ApplyOperator(operation, Motion::BufferStart, count);
            } else {
                MoveToMotion(Motion::BufferStart, count);
            }
            return;
        }
    }

    if (_pendingOperator != 0) {
        const auto operation = _pendingOperator;
        const auto baseCount = _operatorCount * TakeCount();
        _pendingOperator = 0;
        _operatorCount = 1;

        if (character == operation) {
            // dd / yy / cc: the operator acting on whole lines.
            ApplyToLines(operation, baseCount);
            return;
        }
        if (character == U'g') {
            _pendingOperator = operation;
            _operatorCount = baseCount;
            _pendingKey = U'g';
            return;
        }
        if (const auto motion = MotionFromKey(character)) {
            ApplyOperator(operation, *motion, baseCount);
            return;
        }
        // Unknown key: the operator is abandoned and the key acts on its own.
    }

    if (character >= U'1' && character <= U'9') {
        PushDigit(character);
        return;
    }
    if (character == U'0' && _count > 0) {
        PushDigit(character);
        return;
    }

    switch (character) {
        case U'i':
            SetMode(Mode::Insert);
            return;
        case U'a':
            if (_cursor.column < _document.ColumnCount(_cursor.row)) {
                ++_cursor.column;
            }
            SetMode(Mode::Insert);
            return;
        case U'I':
            _cursor.column = 0;
            SetMode(Mode::Insert);
            return;
        case U'A':
            _cursor.column = _document.ColumnCount(_cursor.row);
            SetMode(Mode::Insert);
            return;
        case U'o':
            OpenLine(true);
            return;
        case U'O':
            OpenLine(false);
            return;

        case U'v':
            StartVisual(Mode::Visual);
            return;
        case U'V':
            StartVisual(Mode::VisualLine);
            return;

        case U'd':
        case U'y':
        case U'c':
            _pendingOperator = character;
            _operatorCount = TakeCount();
            return;
        case U'g':
            _pendingKey = U'g';
            return;

        case U'p':
            PasteRegister(_register, false, TakeCount());
            return;
        case U'P':
            PasteRegister(_register, true, TakeCount());
            return;

        case U'u':
            RequestUndo(false);
            return;
        case U'\x12':
            RequestUndo(true);
            return;

        case U'x':
            ApplyOperator(U'd', Motion::Right, TakeCount());
            return;
        case U'X':
            ApplyOperator(U'd', Motion::Left, TakeCount());
            return;
        case U'D':
            ApplyOperator(U'd', Motion::LineEnd, TakeCount());
            return;
        case U'C':
            ApplyOperator(U'c', Motion::LineEnd, TakeCount());
            return;
        case U'Y':
            ApplyToLines(U'y', TakeCount());
            return;
        case U's':
            ApplyOperator(U'd', Motion::Right, TakeCount());
            SetMode(Mode::Insert);
            return;
        case U'S':
            ApplyToLines(U'd', TakeCount());
            SetMode(Mode::Insert);
            return;
        case U'J':
            JoinLines(TakeCount());
            return;

        case U':':
            _commandLine.clear();
            SetMode(Mode::Command);
            return;
        default:
            break;
    }

    if (const auto motion = MotionFromKey(character)) {
        MoveToMotion(*motion, TakeCount());
    }
}

void Session::HandleInsert(const InputEvent& event) {
    switch (event.kind) {
        case Key::Escape:
            SetMode(Mode::Normal);
            // Vim parks the cursor on the last typed character.
            if (_cursor.column > 0) {
                --_cursor.column;
            }
            break;
        case Key::Character:
            for (const auto codepoint : event.text) {
                InsertCodepoint(codepoint);
            }
            break;
        case Key::Enter:
            InsertNewline();
            break;
        case Key::Tab:
            InsertTab();
            break;
        case Key::Backspace:
            Backspace();
            break;
        case Key::Delete:
            DeleteChar();
            break;
        case Key::ArrowUp:
            MoveToMotion(Motion::Up, 1);
            break;
        case Key::ArrowDown:
            MoveToMotion(Motion::Down, 1);
            break;
        case Key::ArrowLeft:
            MoveToMotion(Motion::Left, 1);
            break;
        case Key::ArrowRight:
            MoveToMotion(Motion::Right, 1);
            break;
        case Key::Home:
            MoveToMotion(Motion::LineStart, 1);
            break;
        case Key::End:
            MoveToMotion(Motion::LineEnd, 1);
            break;
        default:
            break;
    }
}

void Session::HandleCommand(const InputEvent& event) {
    switch (event.kind) {
        case Key::Escape:
            _commandLine.clear();
            SetMode(Mode::Normal);
            break;
        case Key::Enter: {
            // Move the line out before executing: the command may quit or start
            // an async write that publishes.
            auto line = std::move(_commandLine);
            _commandLine.clear();
            SetMode(Mode::Normal);
            ExecuteCommand(ParseCommand(line));
            break;
        }
        case Key::Backspace:
            RemoveLastCodepoint(_commandLine);
            break;
        case Key::Character:
            for (const auto codepoint : event.text) {
                if (codepoint >= 0x20 && codepoint != 0x7F) {
                    AppendUtf8(_commandLine, codepoint);
                }
            }
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// Visual mode
// ---------------------------------------------------------------------------

void Session::StartVisual(Mode mode) {
    _visualAnchor = _cursor;
    SetMode(mode);
}

void Session::HandleVisual(const InputEvent& event) {
    switch (event.kind) {
        case Key::Escape:
            SetMode(Mode::Normal);
            break;
        case Key::Character:
            if (!event.text.empty()) {
                HandleVisualCharacter(event.text.front());
            }
            break;
        case Key::ArrowUp:
            MoveToMotion(Motion::Up, TakeCount());
            break;
        case Key::ArrowDown:
            MoveToMotion(Motion::Down, TakeCount());
            break;
        case Key::ArrowLeft:
            MoveToMotion(Motion::Left, TakeCount());
            break;
        case Key::ArrowRight:
            MoveToMotion(Motion::Right, TakeCount());
            break;
        case Key::PageUp:
            MoveToMotion(Motion::Up, static_cast<std::size_t>(PageStep()));
            break;
        case Key::PageDown:
            MoveToMotion(Motion::Down, static_cast<std::size_t>(PageStep()));
            break;
        case Key::Home:
            MoveToMotion(Motion::LineStart, 1);
            break;
        case Key::End:
            MoveToMotion(Motion::LineEnd, 1);
            break;
        default:
            break;
    }
}

void Session::HandleVisualCharacter(char32_t character) {
    if (_pendingKey == U'g') {
        _pendingKey = 0;
        if (character == U'g') {
            MoveToMotion(Motion::BufferStart, TakeCount());
            return;
        }
    }

    if (character >= U'1' && character <= U'9') {
        PushDigit(character);
        return;
    }
    if (character == U'0' && _count > 0) {
        PushDigit(character);
        return;
    }

    switch (character) {
        case U'v':
            SetMode(_mode == Mode::Visual ? Mode::Normal : Mode::Visual);
            return;
        case U'V':
            SetMode(_mode == Mode::VisualLine ? Mode::Normal : Mode::VisualLine);
            return;
        case U'o':
            std::swap(_visualAnchor, _cursor);
            return;
        case U'y':
        case U'd':
        case U'x':
        case U'c': {
            const auto selection = CurrentSelection();
            SetMode(Mode::Normal);
            FinishOperator(character == U'x' ? U'd' : character, selection);
            return;
        }
        case U'g':
            _pendingKey = U'g';
            return;
        default:
            break;
    }

    if (const auto motion = MotionFromKey(character)) {
        MoveToMotion(*motion, TakeCount());
    }
}

auto Session::CurrentSelection() const -> Selection {
    if (_mode != Mode::Visual && _mode != Mode::VisualLine) {
        return {};
    }

    CursorPosition begin = _visualAnchor;
    CursorPosition end = _cursor;
    if (end < begin) {
        std::swap(begin, end);
    }

    if (_mode == Mode::VisualLine) {
        return {
            .from = {begin.row, 0},
            .to = {std::min(end.row + 1, _document.LineCount()), 0},
            .linewise = true,
        };
    }

    // Character-wise selections include the cell under the cursor.
    end.column = std::min(end.column + 1, _document.ColumnCount(end.row));
    return {.from = begin, .to = end, .linewise = false};
}

// ---------------------------------------------------------------------------
// Motions
// ---------------------------------------------------------------------------

auto Session::MotionFromKey(char32_t key) const -> std::optional<Motion> {
    switch (key) {
        case U'h':
            return Motion::Left;
        case U'l':
            return Motion::Right;
        case U'j':
            return Motion::Down;
        case U'k':
            return Motion::Up;
        case U'w':
            return Motion::WordForward;
        case U'b':
            return Motion::WordBackward;
        case U'e':
            return Motion::WordEnd;
        case U'W':
            return Motion::BigWordForward;
        case U'B':
            return Motion::BigWordBackward;
        case U'E':
            return Motion::BigWordEnd;
        case U'0':
            return Motion::LineStart;
        case U'^':
            return Motion::FirstNonBlank;
        case U'$':
            return Motion::LineEnd;
        case U'G':
            return Motion::BufferEnd;
        default:
            return std::nullopt;
    }
}

auto Session::ResolveMotion(Motion motion, std::size_t count) const -> MotionTarget {
    const auto lineCount = _document.LineCount();
    MotionTarget target{.position = _cursor, .linewise = false, .inclusive = false};
    if (lineCount == 0) {
        return target;
    }

    const auto bigWord =
        motion == Motion::BigWordForward || motion == Motion::BigWordBackward ||
        motion == Motion::BigWordEnd;
    count = std::max<std::size_t>(count, 1);

    switch (motion) {
        case Motion::Left:
            target.position.column = (_cursor.column > count) ? _cursor.column - count : 0;
            break;
        case Motion::Right:
            target.position.column =
                std::min(_cursor.column + count, _document.ColumnCount(_cursor.row));
            break;
        case Motion::Down:
            target.position.row = std::min(_cursor.row + count, lineCount - 1);
            target.position.column =
                std::min(_cursor.column, _document.ColumnCount(target.position.row));
            target.linewise = true;
            break;
        case Motion::Up:
            target.position.row = (_cursor.row > count) ? _cursor.row - count : 0;
            target.position.column =
                std::min(_cursor.column, _document.ColumnCount(target.position.row));
            target.linewise = true;
            break;

        case Motion::WordForward:
        case Motion::BigWordForward:
            for (std::size_t step = 0; step < count; ++step) {
                const auto& line = _document.Line(target.position.row);
                const auto length = CodepointCount(line);
                const auto next = NextWordStart(line, target.position.column, bigWord);
                if (next >= length && target.position.row + 1 < lineCount) {
                    ++target.position.row;
                    target.position.column = FirstNonBlank(_document.Line(target.position.row));
                } else {
                    target.position.column = next;
                }
            }
            break;

        case Motion::WordBackward:
        case Motion::BigWordBackward:
            for (std::size_t step = 0; step < count; ++step) {
                if (target.position.column == 0) {
                    if (target.position.row == 0) {
                        break;
                    }
                    --target.position.row;
                    const auto& previous = _document.Line(target.position.row);
                    target.position.column =
                        PreviousWordStart(previous, CodepointCount(previous), bigWord);
                } else {
                    const auto& line = _document.Line(target.position.row);
                    target.position.column =
                        PreviousWordStart(line, target.position.column, bigWord);
                }
            }
            break;

        case Motion::WordEnd:
        case Motion::BigWordEnd:
            target.inclusive = true;
            for (std::size_t step = 0; step < count; ++step) {
                const auto& line = _document.Line(target.position.row);
                const auto length = CodepointCount(line);
                const auto end = WordEnd(line, target.position.column, bigWord);
                if (end + 1 >= length && target.position.row + 1 < lineCount) {
                    ++target.position.row;
                    const auto& next = _document.Line(target.position.row);
                    target.position.column = WordEnd(next, FirstNonBlank(next), bigWord);
                } else {
                    target.position.column = end;
                }
            }
            break;

        case Motion::LineStart:
            target.position.column = 0;
            break;
        case Motion::FirstNonBlank:
            target.position.column = FirstNonBlank(_document.Line(target.position.row));
            break;
        case Motion::LineEnd:
            target.position.column = _document.ColumnCount(target.position.row);
            target.inclusive = true;
            break;

        case Motion::BufferStart:
            target.linewise = true;
            target.position.row = std::min(count, lineCount) - 1;
            target.position.column = FirstNonBlank(_document.Line(target.position.row));
            break;
        case Motion::BufferEnd:
            target.linewise = true;
            target.position.row = (count > 1) ? std::min(count, lineCount) - 1 : lineCount - 1;
            target.position.column = FirstNonBlank(_document.Line(target.position.row));
            break;
    }

    return target;
}

void Session::MoveToMotion(Motion motion, std::size_t count) {
    _cursor = ClampPosition(ResolveMotion(motion, std::max<std::size_t>(count, 1)).position);
}

// ---------------------------------------------------------------------------
// Counts and operators
// ---------------------------------------------------------------------------

void Session::PushDigit(char32_t digit) {
    constexpr std::size_t kMaxCount = 1000000;
    _count = std::min(_count * 10 + static_cast<std::size_t>(digit - U'0'), kMaxCount);
}

auto Session::TakeCount() -> std::size_t {
    const auto count = (_count == 0) ? 1U : _count;
    _count = 0;
    return count;
}

void Session::ResetCounters() {
    _pendingKey = 0;
    _pendingOperator = 0;
    _count = 0;
    _operatorCount = 1;
}

void Session::ApplyOperator(char32_t operation, Motion motion, std::size_t count) {
    const auto target = ResolveMotion(motion, std::max<std::size_t>(count, 1));

    Selection selection;
    if (target.linewise) {
        const auto first = std::min(_cursor.row, target.position.row);
        const auto last = std::max(_cursor.row, target.position.row);
        selection.from = {first, 0};
        selection.to = {std::min(last + 1, _document.LineCount()), 0};
        selection.linewise = true;
    } else {
        CursorPosition begin = _cursor;
        CursorPosition end = target.position;
        if (end < begin) {
            std::swap(begin, end);
        }
        if (target.inclusive) {
            end.column = std::min(end.column + 1, _document.ColumnCount(end.row));
        }
        selection.from = begin;
        selection.to = end;
        selection.linewise = false;
    }

    FinishOperator(operation, selection);
}

void Session::ApplyToLines(char32_t operation, std::size_t count) {
    count = std::max<std::size_t>(count, 1);
    const auto last = std::min(_cursor.row + count, _document.LineCount());
    const Selection selection{
        .from = {_cursor.row, 0},
        .to = {last, 0},
        .linewise = true,
    };
    FinishOperator(operation, selection);
}

void Session::FinishOperator(char32_t operation, const Selection& selection) {
    if (selection.linewise) {
        if (!(selection.from.row < selection.to.row)) {
            return;
        }
    } else if (!(selection.from < selection.to)) {
        return;
    }

    auto taken = ExtractSelection(selection);
    const auto lineCount = selection.linewise
                               ? static_cast<std::size_t>(selection.to.row - selection.from.row)
                               : 0U;
    const auto characterCount = CodepointCount(taken.text);

    if (operation == U'y') {
        _register = std::move(taken);
        (void)Platform::WriteClipboardText(_register.text);
        _cursor = ClampPosition(selection.from);
        _status = selection.linewise ? std::format("{} line(s) yanked", lineCount)
                                     : std::format("{} character(s) yanked", characterCount);
        return;
    }

    _register = std::move(taken);
    (void)Platform::WriteClipboardText(_register.text);
    EraseSelection(selection);

    _status = selection.linewise ? std::format("{} line(s) deleted", lineCount)
                                 : std::format("{} character(s) deleted", characterCount);

    if (operation == U'c') {
        SetMode(Mode::Insert);
    }
}

// ---------------------------------------------------------------------------
// Registers and the clipboard
// ---------------------------------------------------------------------------

auto Session::ExtractSelection(const Selection& selection) const -> Register {
    Register result;
    result.linewise = selection.linewise;

    const auto& lines = _document.Lines();
    if (lines.empty()) {
        return result;
    }
    if (selection.from.row >= lines.size()) {
        return result;
    }

    if (selection.linewise) {
        const auto last = std::min(selection.to.row, lines.size());
        for (auto row = selection.from.row; row < last; ++row) {
            result.text += lines[row];
            result.text += '\n';
        }
        return result;
    }

    if (selection.from.row == selection.to.row) {
        const auto& line = lines[selection.from.row];
        const auto begin = ByteOffsetAt(line, selection.from.column);
        const auto end = ByteOffsetAt(line, selection.to.column);
        if (end > begin) {
            result.text = line.substr(begin, end - begin);
        }
        return result;
    }

    const auto& first = lines[selection.from.row];
    result.text = first.substr(ByteOffsetAt(first, selection.from.column));

    const auto rowsEnd = std::min(selection.to.row, lines.size());
    for (auto row = selection.from.row + 1; row < rowsEnd; ++row) {
        result.text += '\n';
        result.text += lines[row];
    }

    if (selection.to.row < lines.size()) {
        const auto& last = lines[selection.to.row];
        result.text += '\n';
        result.text += last.substr(0, ByteOffsetAt(last, selection.to.column));
    }

    return result;
}

void Session::EraseSelection(const Selection& selection) {
    const auto lineCount = _document.LineCount();
    if (lineCount == 0) {
        return;
    }

    if (selection.linewise) {
        const auto first = std::min(selection.from.row, lineCount - 1);
        const auto last = std::min(selection.to.row, lineCount);
        if (last <= first) {
            return;
        }

        if (last - first >= lineCount) {
            _document.SetText("");
        } else {
            // Erase from the bottom so the indices above stay valid.
            for (auto row = last; row-- > first;) {
                _document.EraseLine(row);
            }
        }
        _document.MarkDirty();
        _cursor = {std::min(first, _document.LineCount() - 1), 0};
        return;
    }

    const auto from = selection.from;
    const auto to = selection.to;
    if (from.row >= lineCount) {
        return;
    }

    if (from.row == to.row) {
        auto& line = _document.Line(from.row);
        const auto begin = ByteOffsetAt(line, from.column);
        const auto end = ByteOffsetAt(line, to.column);
        if (end > begin) {
            line.erase(begin, end - begin);
            _document.MarkDirty();
        }
        _cursor = from;
        return;
    }

    // Join the first and last line and drop everything in between.
    auto& first = _document.Line(from.row);
    std::string tail;
    if (to.row < lineCount) {
        const auto& last = _document.Line(to.row);
        tail = last.substr(ByteOffsetAt(last, to.column));
    }
    first.erase(ByteOffsetAt(first, from.column));
    first += tail;

    for (auto row = std::min(to.row, _document.LineCount() - 1); row > from.row; --row) {
        _document.EraseLine(row);
    }

    _document.MarkDirty();
    _cursor = from;
}

void Session::CopyToClipboard() {
    if (_mode == Mode::Visual || _mode == Mode::VisualLine) {
        const auto selection = CurrentSelection();
        SetMode(Mode::Normal);
        FinishOperator(U'y', selection);
        return;
    }

    _register.text = _document.Line(_cursor.row);
    _register.text += '\n';
    _register.linewise = true;
    (void)Platform::WriteClipboardText(_register.text);
    _status = "1 line copied";
}

auto Session::ClipboardRegister() const -> Register {
    auto text = Platform::ReadClipboardText();
    if (text.empty()) {
        return _register;
    }

    Register external{.text = std::move(text), .linewise = false};
    if (!external.text.empty() && external.text.back() == '\n') {
        external.text.pop_back();
        // A trailing newline means the source was a whole line; anything with
        // more line breaks is ordinary multi-line text.
        external.linewise = external.text.find('\n') == std::string::npos;
    }
    return external;
}

void Session::PasteFromClipboard(bool before) {
    const auto source = ClipboardRegister();
    if (source.Empty() && !source.linewise) {
        // Without a system clipboard (or with an empty one) the internal
        // register is all there is to paste.
        _status = "E: register is empty";
        return;
    }

    // Pasting over a selection replaces it, the way visual mode does in Vim.
    if (_mode == Mode::Visual || _mode == Mode::VisualLine) {
        const auto selection = CurrentSelection();
        SetMode(Mode::Normal);
        EraseSelection(selection);
        _cursor = ClampPosition(selection.from);
        PasteRegister(source, true, 1);
        return;
    }

    PasteRegister(source, before, 1);
}

void Session::PasteRegister(const Register& source, bool before, std::size_t count) {
    if (source.Empty() && !source.linewise) {
        _status = "E: register is empty";
        return;
    }
    count = std::max<std::size_t>(count, 1);

    if (source.linewise) {
        auto lines = SplitLines(source.text);
        // A line-wise register ends with a newline; the split leaves an empty
        // tail that must not become its own line.
        if (lines.size() > 1 && lines.back().empty()) {
            lines.pop_back();
        }
        if (lines.empty()) {
            lines.emplace_back();
        }

        const auto insertAt = before ? _cursor.row : _cursor.row + 1;
        for (std::size_t repeat = 0; repeat < count; ++repeat) {
            for (std::size_t index = 0; index < lines.size(); ++index) {
                _document.InsertLine(insertAt + repeat * lines.size() + index, lines[index]);
            }
        }
        _cursor = {std::min(insertAt, _document.LineCount() - 1), 0};
        _document.MarkDirty();
        return;
    }

    for (std::size_t repeat = 0; repeat < count; ++repeat) {
        PasteText(source.text, before);
    }
    _document.MarkDirty();
}

void Session::PasteText(const std::string& text, bool before) {
    if (text.empty()) {
        return;
    }

    auto parts = SplitLines(text);
    const auto row = _cursor.row;
    std::size_t column = _cursor.column;
    if (!before) {
        column = std::min(column + 1, _document.ColumnCount(row));
    }

    auto& line = _document.Line(row);
    const auto offset = ByteOffsetAt(line, column);

    if (parts.size() == 1) {
        line.insert(offset, parts.front());
        _cursor = {row, column + CodepointCount(parts.front())};
        return;
    }

    const auto tail = line.substr(offset);
    line.erase(offset);
    line += parts.front();
    for (std::size_t index = 1; index < parts.size(); ++index) {
        std::string content = parts[index];
        if (index + 1 == parts.size()) {
            content += tail;
        }
        _document.InsertLine(row + index, std::move(content));
    }

    _cursor = {row + parts.size() - 1, CodepointCount(parts.back())};
}

// ---------------------------------------------------------------------------
// Editing primitives
// ---------------------------------------------------------------------------

void Session::InsertCodepoint(char32_t codepoint) {
    // Control keys arrive as their own InputEvent; a tab is the only control
    // character the buffer stores, and only through Key::Tab.
    if (codepoint < 0x20 || codepoint == 0x7F) {
        return;
    }

    auto& line = CurrentLine();
    std::string encoded;
    AppendUtf8(encoded, codepoint);
    line.insert(CursorByteOffset(), encoded);
    ++_cursor.column;
    _document.MarkDirty();
}

void Session::InsertTab() {
    auto& line = CurrentLine();
    line.insert(CursorByteOffset(), "\t");
    ++_cursor.column;
    _document.MarkDirty();
}

void Session::InsertNewline() {
    auto& line = CurrentLine();
    const auto offset = CursorByteOffset();

    auto tail = line.substr(offset);
    line.erase(offset);
    _document.InsertLine(_cursor.row + 1U, std::move(tail));

    ++_cursor.row;
    _cursor.column = 0;
}

void Session::Backspace() {
    if (_cursor.column > 0) {
        auto& line = CurrentLine();
        const auto end = CursorByteOffset();
        const auto start = ByteOffsetAt(line, _cursor.column - 1U);
        line.erase(start, end - start);
        --_cursor.column;
        _document.MarkDirty();
        return;
    }

    if (_cursor.row == 0) {
        return;
    }

    const auto previousColumns = _document.ColumnCount(_cursor.row - 1U);
    _document.Line(_cursor.row - 1U) += _document.Line(_cursor.row);
    _document.EraseLine(_cursor.row);
    --_cursor.row;
    _cursor.column = previousColumns;
}

void Session::DeleteChar() {
    auto& line = CurrentLine();
    const auto start = CursorByteOffset();
    const auto end = ByteOffsetAt(line, _cursor.column + 1U);

    if (start < end) {
        line.erase(start, end - start);
        _document.MarkDirty();
        return;
    }

    // Past the end of the line: join with the next one.
    if (_cursor.row + 1U >= _document.LineCount()) {
        return;
    }
    line += _document.Line(_cursor.row + 1U);
    _document.EraseLine(_cursor.row + 1U);
}

void Session::OpenLine(bool below) {
    const auto row = below ? _cursor.row + 1U : _cursor.row;
    _document.InsertLine(row, std::string{});
    _cursor.row = row;
    _cursor.column = 0;
    SetMode(Mode::Insert);
}

void Session::JoinLines(std::size_t count) {
    count = std::max<std::size_t>(count, 1);
    bool joined = false;

    for (std::size_t step = 0; step < count && _cursor.row + 1U < _document.LineCount(); ++step) {
        auto& line = _document.Line(_cursor.row);
        const auto next = _document.Line(_cursor.row + 1U);
        // Vim adds a space unless the join point already has whitespace.
        if (!line.empty() && line.back() != ' ' && !next.empty() && next.front() != ' ') {
            line += ' ';
        }
        line += next;
        _document.EraseLine(_cursor.row + 1U);
        joined = true;
    }

    if (joined) {
        _document.MarkDirty();
        _cursor.column = _document.ColumnCount(_cursor.row);
    }
}

// ---------------------------------------------------------------------------
// Ex commands
// ---------------------------------------------------------------------------

void Session::ExecuteCommand(const Command& command) {
    if (!command.error.empty()) {
        _status = command.error;
        return;
    }

    switch (command.kind) {
        case CommandKind::None:
            _status.clear();
            break;
        case CommandKind::Quit:
            RequestQuit(false);
            break;
        case CommandKind::ForceQuit:
            RequestQuit(true);
            break;
        case CommandKind::Write:
            SpawnWrite(ResolveTarget(command.argument), false);
            break;
        case CommandKind::WriteQuit:
        case CommandKind::WriteQuitForce:
            SpawnWrite(ResolveTarget(command.argument), true);
            break;
        case CommandKind::Help:
            _status = std::string{HelpText()};
            break;
        case CommandKind::Operations:
            if (_operationInvoker) {
                _operationInvoker(std::string{}, {});
            } else {
                _status = "E: no operation layer attached";
            }
            break;
        case CommandKind::Operation: {
            if (!_operationInvoker) {
                _status = "E: no operation layer attached";
                break;
            }
            const auto name = command.arguments.empty() ? command.argument : command.arguments.front();
            std::vector<std::string> args;
            if (command.arguments.size() > 1U) {
                args.assign(command.arguments.begin() + 1, command.arguments.end());
            }
            _operationInvoker(name, std::move(args));
            break;
        }
    }
}

auto Session::ResolveTarget(std::string_view argument) const -> std::filesystem::path {
    if (argument.empty()) {
        return _filePath;
    }
    return std::filesystem::path{std::string{argument}};
}

// ---------------------------------------------------------------------------
// Public editing surface (ops layer, scripts, self test)
// ---------------------------------------------------------------------------

void Session::InsertText(std::string_view text) {
    const auto before = _cursor;
    const bool ownTransaction = !_document.Editing();
    if (ownTransaction) {
        _document.BeginEdit();
    }

    for (const auto codepoint : DecodeUtf8(text)) {
        if (codepoint == U'\n') {
            InsertNewline();
        } else if (codepoint == U'\t') {
            InsertTab();
        } else if (codepoint != U'\r') {
            InsertCodepoint(codepoint);
        }
    }

    if (ownTransaction) {
        CommitEdit("insert", before);
    }

    ClampCursor();
    EnsureCursorVisible();
    if (!_quitting) {
        Publish();
    }
}

void Session::SetText(std::string_view text) {
    const auto before = _cursor;
    const bool ownTransaction = !_document.Editing();
    if (ownTransaction) {
        _document.BeginEdit();
    }

    _document.SetText(text);
    _cursor = {};
    _firstRow = 0;
    _firstColumn = 0;
    _visualAnchor = {};
    ResetCounters();
    _mode = Mode::Normal;

    if (ownTransaction) {
        CommitEdit("replace_all", before);
    }

    Publish();
}

void Session::SetStatus(std::string text) {
    _status = std::move(text);
    Publish();
}

void Session::SetMode(Mode mode) {
    _mode = mode;

    // Entering insert mode opens a fresh undo block; leaving it closes the block
    // so the next insert session cannot merge into the previous one.
    _insertBlockOpen = false;
    ResetCounters();
}

void Session::MoveCursor(int deltaRow, int deltaColumn) {
    ClampCursor();

    if (deltaRow < 0) {
        const auto step = static_cast<std::size_t>(-deltaRow);
        _cursor.row = (_cursor.row > step) ? _cursor.row - step : 0U;
    } else if (deltaRow > 0) {
        _cursor.row = std::min(_cursor.row + static_cast<std::size_t>(deltaRow),
                               _document.LineCount() - 1U);
    }

    const auto columns = _document.ColumnCount(_cursor.row);
    if (deltaColumn < 0) {
        const auto step = static_cast<std::size_t>(-deltaColumn);
        _cursor.column = (_cursor.column > step) ? _cursor.column - step : 0U;
    } else if (deltaColumn > 0) {
        _cursor.column = std::min(_cursor.column + static_cast<std::size_t>(deltaColumn), columns);
    }

    _cursor.column = std::min(_cursor.column, _document.ColumnCount(_cursor.row));
}

void Session::RequestQuit(bool force) {
    if (_document.Modified() && !force) {
        _status = "E37: No write since last change (add ! to override)";
        Publish();
        return;
    }

    _quitting = true;
    if (_quitHandler) {
        _quitHandler();
    }
}

auto Session::Text() const -> std::string {
    return _document.ToText();
}

auto Session::Snapshot() const -> ViewState {
    ViewState state;
    state.lineCount = _document.LineCount();
    if (_viewportRows > 0 && state.lineCount > 0) {
        const auto end = std::min(_firstRow + _viewportRows, state.lineCount);
        state.visibleLines.reserve(end - _firstRow);
        for (auto row = _firstRow; row < end; ++row) {
            state.visibleLines.push_back(_document.Line(row));
        }
    }
    state.cursor = _cursor;
    state.editorMode = _mode;
    state.fileName = FileLabel();
    state.status = _status;
    state.commandLine = _commandLine;
    state.modified = _document.Modified();
    state.firstRow = _firstRow;
    state.firstColumn = _firstColumn;

    if (_mode == Mode::Visual || _mode == Mode::VisualLine) {
        const auto selection = CurrentSelection();
        state.hasSelection = true;
        state.selectionLinewise = selection.linewise;
        state.selectionBegin = selection.from;

        if (selection.linewise) {
            const auto lastRow = (selection.to.row > 0) ? selection.to.row - 1 : 0;
            state.selectionEnd = {lastRow, _document.ColumnCount(lastRow)};
        } else if (selection.to.column == 0) {
            if (selection.to.row > selection.from.row) {
                // The selection ended exactly at a line start: the previous line
                // is fully covered and the new one contributes nothing.
                const auto lastRow = selection.to.row - 1;
                state.selectionEnd = {lastRow, _document.ColumnCount(lastRow)};
            } else {
                state.selectionEnd = selection.from;
            }
        } else {
            state.selectionEnd = {selection.to.row, selection.to.column - 1};
        }
    }

    return state;
}

void Session::Publish() {
    if (_viewSink) {
        _viewSink();
    }
}

void Session::SetViewport(std::size_t rows, std::size_t columns) {
    _viewportRows = rows;
    _viewportColumns = columns;
    EnsureCursorVisible();
}

// ---------------------------------------------------------------------------
// Edit transactions and the operation tree
// ---------------------------------------------------------------------------

void Session::CommitEdit(std::string label, CursorPosition before) {
    // EndEdit must always run: it closes the journal even when nobody is
    // listening, otherwise the next transaction would inherit this one's edits.
    auto edits = _document.EndEdit();
    if (edits.empty() || !_editSink) {
        return;
    }

    // Typing inside insert mode is one undo block: the first edit opens it and the
    // rest merge into it, until the mode changes.
    const bool insertMode = (_mode == Mode::Insert);
    const bool merging = insertMode && _insertBlockOpen;
    _insertBlockOpen = insertMode;

    if (insertMode) {
        label = "insert";
    }

    _editSink(std::move(label), std::move(edits), before, _cursor, merging);
}

void Session::RequestUndo(bool redo) {
    _pendingKey = 0;
    _pendingOperator = 0;
    _count = 0;
    _operatorCount = 1;

    // Vim keeps undo out of insert and command mode; the operation tree would
    // otherwise swallow a half-typed command.
    if (_mode == Mode::Insert || _mode == Mode::Command) {
        return;
    }

    if (!_undoHandler) {
        _status = "E: no operation tree attached";
        Publish();
        return;
    }

    if (!_undoHandler(redo)) {
        _status = redo ? "Already at the newest change" : "Already at the oldest change";
        Publish();
    }
}

void Session::RestoreCursor(CursorPosition position) {
    _cursor = ClampPosition(position);
    EnsureCursorVisible();
}

auto Session::DescribeKey(const InputEvent& event) -> std::string {
    switch (event.kind) {
        case Key::Character: {
            std::string text;
            for (const auto codepoint : event.text) {
                AppendUtf8(text, codepoint);
            }
            return text.empty() ? std::string{"input"} : text;
        }
        case Key::Enter:
            return "enter";
        case Key::Tab:
            return "tab";
        case Key::Backspace:
            return "backspace";
        case Key::Delete:
            return "delete";
        case Key::Paste:
            return "paste";
        case Key::Undo:
            return "undo";
        case Key::Redo:
            return "redo";
        case Key::None:
            return "input";
        case Key::Escape:
        case Key::ArrowUp:
        case Key::ArrowDown:
        case Key::ArrowLeft:
        case Key::ArrowRight:
        case Key::Home:
        case Key::End:
        case Key::PageUp:
        case Key::PageDown:
        case Key::Save:
        case Key::Quit:
        case Key::Copy:
            break;
    }
    return "motion";
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

auto Session::PageStep() const noexcept -> int {
    if (_viewportRows > 1U) {
        return static_cast<int>(_viewportRows - 1U);
    }
    return 10;
}

auto Session::CurrentLine() -> std::string& {
    if (_cursor.row >= _document.LineCount()) {
        return _document.Line(_document.LineCount() - 1U);
    }
    return _document.Line(_cursor.row);
}

auto Session::CursorByteOffset() const -> std::size_t {
    if (_cursor.row >= _document.LineCount()) {
        return 0;
    }
    return ByteOffsetAt(_document.Line(_cursor.row), _cursor.column);
}

auto Session::FileLabel() const -> std::string {
    if (_filePath.empty()) {
        return "[No Name]";
    }
    return _filePath.filename().string();
}

auto Session::ClampPosition(CursorPosition position) const -> CursorPosition {
    const auto lineCount = _document.LineCount();
    if (lineCount == 0) {
        return {};
    }
    position.row = std::min(position.row, lineCount - 1);
    position.column = std::min(position.column, _document.ColumnCount(position.row));
    return position;
}

void Session::ClampCursor() {
    _cursor = ClampPosition(_cursor);
}

void Session::EnsureCursorVisible() {
    const auto lineCount = _document.LineCount();

    if (_viewportRows > 0) {
        if (_cursor.row < _firstRow) {
            _firstRow = _cursor.row;
        }
        if (_cursor.row >= _firstRow + _viewportRows) {
            _firstRow = _cursor.row - _viewportRows + 1U;
        }
        const auto maxFirstRow = (lineCount > _viewportRows) ? lineCount - _viewportRows : 0U;
        _firstRow = std::min(_firstRow, maxFirstRow);
    }

    if (_viewportColumns > 0) {
        if (_cursor.column < _firstColumn) {
            _firstColumn = _cursor.column;
        }
        if (_cursor.column >= _firstColumn + _viewportColumns) {
            _firstColumn = _cursor.column - _viewportColumns + 1U;
        }
    }
}

} // namespace Clavix::Core

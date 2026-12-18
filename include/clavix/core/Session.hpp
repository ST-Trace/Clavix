#pragma once

#include <asio.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "clavix/async/Runtime.hpp"
#include "clavix/core/Command.hpp"
#include "clavix/core/Register.hpp"
#include "clavix/core/TextBuffer.hpp"
#include "clavix/core/View.hpp"

namespace Clavix::Core {

/// Owns the document and the editing state.
///
/// Every method here runs on the engine strand (see Async::Runtime). The
/// front-end sends input events in and gets immutable view snapshots out;
/// nothing else crosses the boundary.
class Session {
public:
    /// Called when the view may have changed. No snapshot travels through the
    /// sink: the back-end asks for a windowed `Snapshot()` at paint time.
    using ViewSink = std::function<void()>;
    using QuitHandler = std::function<void()>;
    /// Receives one edit transaction: a label, the journal that reproduces it, the
    /// cursor on both sides, and whether the journal belongs to the previous
    /// transaction (insert-mode typing) instead of starting a new undo step.
    using EditSink = std::function<void(std::string label, std::vector<LineEdit> edits,
                                        CursorPosition before, CursorPosition after, bool merge)>;
    /// `u` / Ctrl-R. Returns true when the document actually moved.
    using UndoHandler = std::function<bool(bool redo)>;
    /// `:op <name>` and, later, scripts. An empty name asks for the catalogue.
    using OperationInvoker = std::function<void(std::string name, std::vector<std::string> args)>;

    Session(Async::Runtime& runtime, std::filesystem::path file);

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void SetViewSink(ViewSink sink);
    void SetQuitHandler(QuitHandler handler);
    void SetEditSink(EditSink sink);
    void SetUndoHandler(UndoHandler handler);
    void SetOperationInvoker(OperationInvoker invoker);

    [[nodiscard]] auto FilePath() const noexcept -> const std::filesystem::path& {
        return _filePath;
    }
    [[nodiscard]] auto Document() noexcept -> TextBuffer& { return _document; }
    [[nodiscard]] auto Document() const noexcept -> const TextBuffer& { return _document; }
    [[nodiscard]] auto CurrentMode() const noexcept -> Mode { return _mode; }
    [[nodiscard]] auto CurrentRegister() const noexcept -> const Register& { return _register; }

    /// Terminal size in text cells, reported by the front-end. The session keeps
    /// the scroll origin inside these bounds so the caret is always visible.
    /// Does not notify the view sink: the caller (the server) requests a repaint.
    void SetViewport(std::size_t rows, std::size_t columns);

    /// Apply a front-end input event (strand only).
    void Dispatch(const InputEvent& event);

    /// Push a snapshot to the view sink (strand only).
    void Publish();

    /// Load / write the document through asio's file I/O.
    [[nodiscard]] auto OpenFile() -> asio::awaitable<void>;
    [[nodiscard]] auto SaveFile() -> asio::awaitable<bool>;

    /// Operation surface used by the ops layer and, through it, by scripts.
    void InsertText(std::string_view text);
    void SetText(std::string_view text);
    void SetStatus(std::string text);
    void SetMode(Mode mode);
    void MoveCursor(int deltaRow, int deltaColumn);
    /// Put the cursor back after an undo / redo step, without journaling.
    void RestoreCursor(CursorPosition position);
    void RequestQuit(bool force);
    [[nodiscard]] auto Text() const -> std::string;
    /// Fill a view for the current state. Only the visible window of lines is
    /// copied (`visibleLines`), never the whole document.
    [[nodiscard]] auto Snapshot() const -> ViewState;

private:
    /// Motions understood by both plain movement and operator-pending mode.
    enum class Motion : std::uint8_t {
        Left,
        Right,
        Down,
        Up,
        WordForward,
        WordBackward,
        WordEnd,
        BigWordForward,
        BigWordBackward,
        BigWordEnd,
        LineStart,
        FirstNonBlank,
        LineEnd,
        BufferStart,
        BufferEnd,
    };

    struct MotionTarget {
        CursorPosition position;
        /// The motion addresses whole lines (`j`, `k`, `gg`, `G`, `dj`).
        bool linewise{false};
        /// The motion includes the character it lands on (`e`, `$`).
        bool inclusive{false};
    };

    /// Half-open text range: `from` is the first cell, `to` is one past the
    /// last one. A line-wise selection spans `[from.row, to.row)`.
    struct Selection {
        CursorPosition from;
        CursorPosition to;
        bool linewise{false};
    };

    // --- key handling
    void DispatchInner(const InputEvent& event);
    void HandleNormal(const InputEvent& event);
    void HandleNormalCharacter(char32_t character);
    void HandleInsert(const InputEvent& event);
    void HandleCommand(const InputEvent& event);
    void HandleVisual(const InputEvent& event);
    void HandleVisualCharacter(char32_t character);

    // --- motions
    [[nodiscard]] auto MotionFromKey(char32_t key) const -> std::optional<Motion>;
    [[nodiscard]] auto ResolveMotion(Motion motion, std::size_t count) const -> MotionTarget;
    void MoveToMotion(Motion motion, std::size_t count);

    // --- counts and operators
    void PushDigit(char32_t digit);
    void ResetCounters();
    [[nodiscard]] auto TakeCount() -> std::size_t;
    void ApplyOperator(char32_t operation, Motion motion, std::size_t count);
    void ApplyToLines(char32_t operation, std::size_t count);
    void FinishOperator(char32_t operation, const Selection& selection);
    void StartVisual(Mode mode);
    [[nodiscard]] auto CurrentSelection() const -> Selection;

    // --- registers and the clipboard
    [[nodiscard]] auto ExtractSelection(const Selection& selection) const -> Register;
    void EraseSelection(const Selection& selection);
    [[nodiscard]] auto ClipboardRegister() const -> Register;
    void CopyToClipboard();
    void PasteFromClipboard(bool before);
    void PasteRegister(const Register& source, bool before, std::size_t count);
    void PasteText(const std::string& text, bool before);

    // --- editing primitives
    void InsertCodepoint(char32_t codepoint);
    void InsertTab();
    void InsertNewline();
    void Backspace();
    void DeleteChar();
    void OpenLine(bool below);
    void JoinLines(std::size_t count);

    // --- commands
    void ExecuteCommand(const Command& command);
    void SpawnWrite(std::filesystem::path target, bool quitAfter);
    [[nodiscard]] auto WriteTo(std::filesystem::path target) -> asio::awaitable<bool>;
    [[nodiscard]] auto SaveAndMaybeQuit(std::filesystem::path target, bool quitAfter)
        -> asio::awaitable<void>;
    [[nodiscard]] auto ResolveTarget(std::string_view argument) const -> std::filesystem::path;

    // --- edit transactions
    /// Close the open transaction and hand its journal to the edit sink.
    void CommitEdit(std::string label, CursorPosition before);
    void RequestUndo(bool redo);
    [[nodiscard]] static auto DescribeKey(const InputEvent& event) -> std::string;

    // --- helpers
    void ClampCursor();
    [[nodiscard]] auto ClampPosition(CursorPosition position) const -> CursorPosition;
    void EnsureCursorVisible();
    [[nodiscard]] auto PageStep() const noexcept -> int;
    [[nodiscard]] auto CurrentLine() -> std::string&;
    [[nodiscard]] auto CursorByteOffset() const -> std::size_t;
    [[nodiscard]] auto FileLabel() const -> std::string;

    Async::Runtime& _runtime;
    std::filesystem::path _filePath;
    TextBuffer _document;
    CursorPosition _cursor;
    Mode _mode{Mode::Normal};
    std::string _status;
    std::string _commandLine;

    /// First key of a multi-key normal-mode sequence (`g`).
    char32_t _pendingKey{0};
    /// Operator waiting for its motion (`d`, `y`, `c`).
    char32_t _pendingOperator{0};
    /// Digits typed so far, 0 when none.
    std::size_t _count{0};
    /// Count typed before the operator, multiplied with the motion's count.
    std::size_t _operatorCount{1};

    Register _register;
    CursorPosition _visualAnchor;
    /// An insert-mode undo block is open: the next edit merges into it instead of
    /// starting a new node.
    bool _insertBlockOpen{false};

    std::size_t _viewportRows{0};
    std::size_t _viewportColumns{0};
    std::size_t _firstRow{0};
    std::size_t _firstColumn{0};
    bool _quitting{false};
    ViewSink _viewSink;
    QuitHandler _quitHandler;
    EditSink _editSink;
    UndoHandler _undoHandler;
    OperationInvoker _operationInvoker;
};

} // namespace Clavix::Core

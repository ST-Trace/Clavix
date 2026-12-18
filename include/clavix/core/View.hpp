#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Clavix::Core {

enum class Mode : std::uint8_t {
    Normal,
    Insert,
    Command,
    /// Character-wise selection, entered with `v`.
    Visual,
    /// Line-wise selection, entered with `V`.
    VisualLine,
};

[[nodiscard]] constexpr auto ModeName(Mode mode) noexcept -> const char* {
    switch (mode) {
        case Mode::Normal:
            return "NORMAL";
        case Mode::Insert:
            return "INSERT";
        case Mode::Command:
            return "COMMAND";
        case Mode::Visual:
            return "VISUAL";
        case Mode::VisualLine:
            return "V-LINE";
    }
    return "NORMAL";
}

enum class Key : std::uint8_t {
    None,
    Character,
    Escape,
    Enter,
    Tab,
    Backspace,
    Delete,
    ArrowUp,
    ArrowDown,
    ArrowLeft,
    ArrowRight,
    Home,
    End,
    PageUp,
    PageDown,
    /// Front-end shortcut for `:w`.
    Save,
    /// Front-end shortcut for `:q!`.
    Quit,
    /// Front-end shortcut for a clipboard copy (Ctrl-C).
    Copy,
    /// Front-end shortcut for a clipboard paste (Ctrl-V).
    Paste,
    /// `u`, or a front-end shortcut (Ctrl-Z).
    Undo,
    /// Ctrl-R.
    Redo,
};

/// A front-end agnostic input event. The terminal layer decodes its UTF-16 key
/// records into codepoints, so the core never deals with terminal encodings.
struct InputEvent {
    Key kind{Key::None};
    /// Key::Character only: one or more codepoints (an input method may deliver
    /// a whole cluster at once).
    std::u32string text;
};

/// Cursor position. `row` is a line index, `column` counts codepoints rather
/// than bytes, so multi-byte text moves one cell per key like in the front-end.
struct CursorPosition {
    std::size_t row{0};
    std::size_t column{0};

    auto operator<=>(const CursorPosition&) const = default;
};

/// Immutable snapshot handed from the engine strand to the renderer. The
/// renderer only ever paints the visible window carried here; it never reads
/// the live buffer or sees rows that scroll off screen.
struct ViewState {
    /// Total number of lines in the document.
    std::size_t lineCount{0};
    /// Only the rows that fit in the viewport: `visibleLines[i]` is document
    /// row `firstRow + i`. Copying only this slice keeps a snapshot bounded by
    /// the screen height instead of the document size.
    std::vector<std::string> visibleLines;
    CursorPosition cursor;
    Mode editorMode{Mode::Normal};
    std::string fileName;
    /// Transient message (errors, write confirmations).
    std::string status;
    /// Text typed after `:` while Mode::Command is active.
    std::string commandLine;
    bool modified{false};
    /// Scroll origin, kept in sync with the cursor by the session so the
    /// front-end stays dumb.
    std::size_t firstRow{0};
    std::size_t firstColumn{0};

    /// Selection carried by Mode::Visual / Mode::VisualLine. `begin` and `end`
    /// are inclusive cells; for a line-wise selection only the rows matter.
    bool hasSelection{false};
    bool selectionLinewise{false};
    CursorPosition selectionBegin;
    CursorPosition selectionEnd;

    /// Filled in by the back-end from its operation tree, so the renderer can show
    /// whether `u` / Ctrl-R would do anything.
    bool canUndo{false};
    bool canRedo{false};
};

} // namespace Clavix::Core

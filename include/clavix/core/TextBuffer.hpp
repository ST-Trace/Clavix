#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "clavix/text/Utf8.hpp"

namespace Clavix::Core {

/// One primitive change, recorded while an edit transaction is open.
///
/// The granularity is a line range, not a character: a line is the smallest thing
/// the buffer addresses cheaply, and storing whole lines makes replay exact
/// without re-deriving any UTF-8 offsets.
///
/// Every primitive carries the row index it was applied at, so a list of them can
/// be replayed forward (redo) or in reverse (undo) and land in the same state.
struct LineEdit {
    enum class Kind : std::uint8_t {
        /// Exactly one row changed content; `before`/`after` hold one line each.
        ReplaceLine,
        /// Lines inserted at `row`; `after` holds them.
        InsertLines,
        /// Lines removed at `row`; `before` holds them.
        EraseLines,
        /// The whole document was replaced; both lists hold every line.
        ReplaceAll,
    };

    Kind kind{Kind::ReplaceLine};
    std::size_t row{0};
    std::vector<std::string> before{};
    std::vector<std::string> after{};
};

/// Minimal line-oriented text buffer.
///
/// A rope / piece table replaces this once the document model needs incremental
/// edits; every other layer only sees line access, so the swap stays local.
///
/// Editing transactions: BeginEdit() arms a journal, every mutation made until
/// EndEdit() is recorded as LineEdit primitives, and EndEdit() returns them. That
/// journal is what the operation tree stores, so undo costs only the lines that
/// actually changed -- never a full-document copy.
class TextBuffer {
public:
    TextBuffer();

    [[nodiscard]] auto Lines() const noexcept -> const std::vector<std::string>& {
        return _lines;
    }
    [[nodiscard]] auto LineCount() const noexcept -> std::size_t { return _lines.size(); }

    /// Mutable access for the editing primitives. While a transaction is open the
    /// previous content of the row is captured first, which is what makes undo work
    /// without every call site having to remember its own before-image.
    [[nodiscard]] auto Line(std::size_t row) -> std::string&;
    [[nodiscard]] auto Line(std::size_t row) const -> const std::string&;

    /// Length of a row in codepoints, which is what the cursor counts.
    [[nodiscard]] auto ColumnCount(std::size_t row) const noexcept -> std::size_t;

    void InsertLine(std::size_t index, std::string text);
    void EraseLine(std::size_t index);

    void SetText(std::string_view text);
    [[nodiscard]] auto ToText() const -> std::string;

    // --- editing transactions ------------------------------------------------
    void BeginEdit();
    /// Close the transaction and hand back its primitives, in application order.
    [[nodiscard]] auto EndEdit() -> std::vector<LineEdit>;
    [[nodiscard]] auto Editing() const noexcept -> bool { return _editing; }

    /// Replay recorded primitives. Neither one records anything itself: undo must
    /// not become an undoable edit.
    void ApplyForward(const std::vector<LineEdit>& edits);
    void ApplyInverse(const std::vector<LineEdit>& edits);

    [[nodiscard]] auto Modified() const noexcept -> bool { return _modified; }
    void MarkClean() noexcept { _modified = false; }
    void MarkDirty() noexcept { _modified = true; }

private:
    void CaptureBefore(std::size_t row);
    /// Turn captured before-images into ReplaceLine primitives, in capture order.
    /// Called before any structural change, because rows shift under it.
    void FlushCaptures();
    void ReplaceAll(std::vector<std::string> lines);
    void Record(LineEdit edit);

    std::vector<std::string> _lines;
    bool _modified{false};

    bool _editing{false};
    bool _applying{false};
    std::vector<LineEdit> _journal;
    std::vector<std::pair<std::size_t, std::string>> _captures;
};

} // namespace Clavix::Core

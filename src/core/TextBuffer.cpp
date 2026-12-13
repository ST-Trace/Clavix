#include "clavix/core/TextBuffer.hpp"

#include <algorithm>
#include <utility>

namespace Clavix::Core {

using namespace Clavix::Text;

TextBuffer::TextBuffer()
    : _lines{std::string{}} {}

auto TextBuffer::Line(std::size_t row) -> std::string& {
    CaptureBefore(row);
    return _lines[row];
}

auto TextBuffer::Line(std::size_t row) const -> const std::string& {
    return _lines[row];
}

auto TextBuffer::ColumnCount(std::size_t row) const noexcept -> std::size_t {
    if (row >= _lines.size()) {
        return 0;
    }
    return CodepointCount(_lines[row]);
}

void TextBuffer::InsertLine(std::size_t index, std::string text) {
    if (index > _lines.size()) {
        index = _lines.size();
    }

    if (_editing && !_applying) {
        FlushCaptures();
        Record(LineEdit{.kind = LineEdit::Kind::InsertLines,
                        .row = index,
                        .before = {},
                        .after = {text}});
    }

    _lines.insert(_lines.begin() + static_cast<std::ptrdiff_t>(index), std::move(text));
    _modified = true;
}

void TextBuffer::EraseLine(std::size_t index) {
    if (_lines.size() <= 1U || index >= _lines.size()) {
        return;
    }

    if (_editing && !_applying) {
        FlushCaptures();
        Record(LineEdit{.kind = LineEdit::Kind::EraseLines,
                        .row = index,
                        .before = {_lines[index]},
                        .after = {}});
    }

    _lines.erase(_lines.begin() + static_cast<std::ptrdiff_t>(index));
    _modified = true;
}

void TextBuffer::SetText(std::string_view text) {
    std::vector<std::string> lines;

    std::size_t start = 0;
    for (;;) {
        const auto newline = text.find('\n', start);
        const auto end = (newline == std::string_view::npos) ? text.size() : newline;

        std::string line{text.substr(start, end - start)};
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));

        if (newline == std::string_view::npos) {
            break;
        }
        start = newline + 1;
    }

    // An empty document is still one (empty) line.
    if (lines.empty()) {
        lines.emplace_back();
    }

    ReplaceAll(std::move(lines));
    _modified = false;
}

auto TextBuffer::ToText() const -> std::string {
    std::string result;
    for (std::size_t row = 0; row < _lines.size(); ++row) {
        result += _lines[row];
        if (row + 1U < _lines.size()) {
            result += '\n';
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// Editing transactions
// ---------------------------------------------------------------------------

void TextBuffer::BeginEdit() {
    if (_editing) {
        return;
    }
    _editing = true;
    _journal.clear();
    _captures.clear();
}

auto TextBuffer::EndEdit() -> std::vector<LineEdit> {
    if (!_editing) {
        return {};
    }

    FlushCaptures();
    _editing = false;

    auto journal = std::move(_journal);
    _journal.clear();
    _captures.clear();
    return journal;
}

void TextBuffer::ApplyForward(const std::vector<LineEdit>& edits) {
    if (edits.empty()) {
        return;
    }

    _applying = true;
    for (const auto& edit : edits) {
        switch (edit.kind) {
            case LineEdit::Kind::ReplaceLine:
                if (edit.row < _lines.size() && !edit.after.empty()) {
                    _lines[edit.row] = edit.after.front();
                }
                break;
            case LineEdit::Kind::InsertLines:
                _lines.insert(_lines.begin() + static_cast<std::ptrdiff_t>(edit.row),
                              edit.after.begin(), edit.after.end());
                break;
            case LineEdit::Kind::EraseLines: {
                const auto count = std::min(edit.before.size(), _lines.size() - edit.row);
                _lines.erase(_lines.begin() + static_cast<std::ptrdiff_t>(edit.row),
                             _lines.begin() + static_cast<std::ptrdiff_t>(edit.row + count));
                break;
            }
            case LineEdit::Kind::ReplaceAll:
                _lines = edit.after;
                if (_lines.empty()) {
                    _lines.emplace_back();
                }
                break;
        }
    }
    _applying = false;
    _modified = true;
}

void TextBuffer::ApplyInverse(const std::vector<LineEdit>& edits) {
    if (edits.empty()) {
        return;
    }

    _applying = true;
    for (auto iterator = edits.rbegin(); iterator != edits.rend(); ++iterator) {
        const auto& edit = *iterator;
        switch (edit.kind) {
            case LineEdit::Kind::ReplaceLine:
                if (edit.row < _lines.size() && !edit.before.empty()) {
                    _lines[edit.row] = edit.before.front();
                }
                break;
            case LineEdit::Kind::InsertLines: {
                const auto count = std::min(edit.after.size(), _lines.size() - edit.row);
                _lines.erase(_lines.begin() + static_cast<std::ptrdiff_t>(edit.row),
                             _lines.begin() + static_cast<std::ptrdiff_t>(edit.row + count));
                break;
            }
            case LineEdit::Kind::EraseLines:
                _lines.insert(_lines.begin() + static_cast<std::ptrdiff_t>(edit.row),
                              edit.before.begin(), edit.before.end());
                break;
            case LineEdit::Kind::ReplaceAll:
                _lines = edit.before;
                if (_lines.empty()) {
                    _lines.emplace_back();
                }
                break;
        }
    }
    _applying = false;
    _modified = true;
}

void TextBuffer::CaptureBefore(std::size_t row) {
    if (!_editing || _applying || row >= _lines.size()) {
        return;
    }

    const auto known = std::any_of(_captures.begin(), _captures.end(),
                                   [row](const auto& entry) { return entry.first == row; });
    if (known) {
        return;
    }

    _captures.emplace_back(row, _lines[row]);
}

void TextBuffer::FlushCaptures() {
    for (auto& [row, before] : _captures) {
        if (row >= _lines.size()) {
            continue;
        }
        if (_lines[row] == before) {
            continue;
        }
        Record(LineEdit{.kind = LineEdit::Kind::ReplaceLine,
                        .row = row,
                        .before = {std::move(before)},
                        .after = {_lines[row]}});
    }
    _captures.clear();
}

void TextBuffer::ReplaceAll(std::vector<std::string> lines) {
    if (_editing && !_applying) {
        _captures.clear();
        Record(LineEdit{.kind = LineEdit::Kind::ReplaceAll,
                        .row = 0,
                        .before = _lines,
                        .after = lines});
    }
    _lines = std::move(lines);
}

void TextBuffer::Record(LineEdit edit) {
    if (!_editing || _applying) {
        return;
    }
    _journal.push_back(std::move(edit));
}

} // namespace Clavix::Core

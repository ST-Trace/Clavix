#include "clavix/core/Motion.hpp"

#include <algorithm>
#include <string>

#include "clavix/text/Utf8.hpp"

namespace Clavix::Core {

using namespace Clavix::Text;

namespace {

[[nodiscard]] constexpr auto IsBlank(char32_t codepoint) noexcept -> bool {
    return codepoint == U' ' || codepoint == U'\t' || codepoint == U'\u3000';
}

auto ClassOf(char32_t codepoint, bool bigWord) -> CharClass {
    if (IsBlank(codepoint)) {
        return CharClass::Whitespace;
    }
    if (bigWord) {
        // Vim's `W` / `B` / `E` treat every non-blank character alike.
        return CharClass::Word;
    }
    if (codepoint >= 0x80) {
        // Non-ASCII text (CJK, accented letters) counts as word characters
        // rather than punctuation, which is what users expect when moving
        // through a sentence.
        return CharClass::Word;
    }
    if ((codepoint >= U'a' && codepoint <= U'z') || (codepoint >= U'A' && codepoint <= U'Z') ||
        (codepoint >= U'0' && codepoint <= U'9') || codepoint == U'_') {
        return CharClass::Word;
    }
    return CharClass::Punctuation;
}

auto NextWordStartIn(const std::u32string& text, std::size_t column, bool bigWord) -> std::size_t {
    const auto size = text.size();
    if (column >= size) {
        return size;
    }

    const auto currentClass = ClassOf(text[column], bigWord);
    std::size_t index = column;
    while (index < size && ClassOf(text[index], bigWord) == currentClass) {
        ++index;
    }
    while (index < size && ClassOf(text[index], bigWord) == CharClass::Whitespace) {
        ++index;
    }
    return index;
}

auto PreviousWordStartIn(const std::u32string& text, std::size_t column, bool bigWord)
    -> std::size_t {
    if (text.empty() || column == 0) {
        return 0;
    }

    std::size_t index = std::min(column, text.size() - 1);
    if (index > 0) {
        --index;
    }
    while (index > 0 && ClassOf(text[index], bigWord) == CharClass::Whitespace) {
        --index;
    }
    if (ClassOf(text[index], bigWord) == CharClass::Whitespace) {
        return 0;
    }

    const auto currentClass = ClassOf(text[index], bigWord);
    while (index > 0 && ClassOf(text[index - 1], bigWord) == currentClass) {
        --index;
    }
    return index;
}

auto WordEndIn(const std::u32string& text, std::size_t column, bool bigWord) -> std::size_t {
    const auto size = text.size();
    if (size == 0) {
        return 0;
    }

    std::size_t index = std::min(column, size - 1);
    if (ClassOf(text[index], bigWord) == CharClass::Whitespace) {
        while (index < size && ClassOf(text[index], bigWord) == CharClass::Whitespace) {
            ++index;
        }
        if (index >= size) {
            return size - 1;
        }
    }

    const auto currentClass = ClassOf(text[index], bigWord);
    while (index + 1 < size && ClassOf(text[index + 1], bigWord) == currentClass) {
        ++index;
    }
    return index;
}

} // namespace

auto ClassifyCodepoint(char32_t codepoint, bool bigWord) -> CharClass {
    return ClassOf(codepoint, bigWord);
}

auto NextWordStart(std::string_view line, std::size_t column, bool bigWord) -> std::size_t {
    const auto text = DecodeUtf8(line);
    return NextWordStartIn(text, column, bigWord);
}

auto PreviousWordStart(std::string_view line, std::size_t column, bool bigWord) -> std::size_t {
    const auto text = DecodeUtf8(line);
    return PreviousWordStartIn(text, column, bigWord);
}

auto WordEnd(std::string_view line, std::size_t column, bool bigWord) -> std::size_t {
    const auto text = DecodeUtf8(line);
    return WordEndIn(text, column, bigWord);
}

auto FirstNonBlank(std::string_view line) -> std::size_t {
    const auto text = DecodeUtf8(line);
    std::size_t index = 0;
    while (index < text.size() && ClassOf(text[index], false) == CharClass::Whitespace) {
        ++index;
    }
    // An all-blank line has no first non-blank: park on column 0 like Vim.
    return (index < text.size()) ? index : 0;
}

} // namespace Clavix::Core

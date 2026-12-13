#include "clavix/text/Utf8.hpp"

namespace Clavix::Text {

namespace {

constexpr char32_t kReplacement = 0xFFFD;

[[nodiscard]] constexpr auto IsContinuation(unsigned char byte) noexcept -> bool {
    return (byte & 0xC0U) == 0x80U;
}

} // namespace

auto CodepointCount(std::string_view text) noexcept -> std::size_t {
    std::size_t count = 0;
    for (const char character : text) {
        if (!IsContinuation(static_cast<unsigned char>(character))) {
            ++count;
        }
    }
    return count;
}

auto CodepointLength(std::string_view text, std::size_t byteOffset) noexcept -> std::size_t {
    if (byteOffset >= text.size()) {
        return 0;
    }

    const auto lead = static_cast<unsigned char>(text[byteOffset]);
    std::size_t length = 1;
    if ((lead & 0xE0U) == 0xC0U) {
        length = 2;
    } else if ((lead & 0xF0U) == 0xE0U) {
        length = 3;
    } else if ((lead & 0xF8U) == 0xF0U) {
        length = 4;
    }

    if (byteOffset + length > text.size()) {
        return text.size() - byteOffset;
    }
    for (std::size_t index = 1; index < length; ++index) {
        if (!IsContinuation(static_cast<unsigned char>(text[byteOffset + index]))) {
            return index;
        }
    }
    return length;
}

auto ByteOffsetAt(std::string_view text, std::size_t index) noexcept -> std::size_t {
    std::size_t offset = 0;
    std::size_t seen = 0;
    while (offset < text.size() && seen < index) {
        offset += CodepointLength(text, offset);
        ++seen;
    }
    return offset;
}

auto CodepointAt(std::string_view text, std::size_t byteOffset) noexcept -> char32_t {
    if (byteOffset >= text.size()) {
        return 0;
    }

    const auto length = CodepointLength(text, byteOffset);
    const auto lead = static_cast<unsigned char>(text[byteOffset]);

    if (length == 1) {
        return (lead < 0x80U) ? static_cast<char32_t>(lead) : kReplacement;
    }

    char32_t codepoint = static_cast<char32_t>(lead & (0x7FU >> length));
    for (std::size_t index = 1; index < length; ++index) {
        codepoint = static_cast<char32_t>(
            (codepoint << 6) | (static_cast<unsigned char>(text[byteOffset + index]) & 0x3FU));
    }
    return codepoint;
}

auto DecodeUtf8(std::string_view text) -> std::u32string {
    std::u32string result;
    result.reserve(CodepointCount(text));

    std::size_t offset = 0;
    while (offset < text.size()) {
        result.push_back(CodepointAt(text, offset));
        offset += CodepointLength(text, offset);
    }
    return result;
}

void AppendUtf8(std::string& target, char32_t codepoint) {
    if (codepoint <= 0x7FU) {
        target.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FFU) {
        target.push_back(static_cast<char>(0xC0U | (codepoint >> 6)));
        target.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    } else if (codepoint <= 0xFFFFU) {
        target.push_back(static_cast<char>(0xE0U | (codepoint >> 12)));
        target.push_back(static_cast<char>(0x80U | ((codepoint >> 6) & 0x3FU)));
        target.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    } else {
        target.push_back(static_cast<char>(0xF0U | (codepoint >> 18)));
        target.push_back(static_cast<char>(0x80U | ((codepoint >> 12) & 0x3FU)));
        target.push_back(static_cast<char>(0x80U | ((codepoint >> 6) & 0x3FU)));
        target.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
    }
}

void RemoveLastCodepoint(std::string& text) {
    while (!text.empty() && IsContinuation(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    if (!text.empty()) {
        text.pop_back();
    }
}

namespace {

/// Ranges follow the Unicode East Asian Width property (W and F) plus the usual
/// zero-width blocks: combining marks, joiners and variation selectors. Not a
/// full wcwidth table -- it covers what shows up in source code and file names.
[[nodiscard]] constexpr auto IsZeroWidth(char32_t codepoint) noexcept -> bool {
    return (codepoint >= 0x0300U && codepoint <= 0x036FU) ||
           (codepoint >= 0x0483U && codepoint <= 0x0489U) ||
           (codepoint >= 0x0591U && codepoint <= 0x05BDU) ||
           (codepoint >= 0x0610U && codepoint <= 0x061AU) ||
           (codepoint >= 0x064BU && codepoint <= 0x065FU) || codepoint == 0x0670U ||
           (codepoint >= 0x06D6U && codepoint <= 0x06DCU) || codepoint == 0x0E31U ||
           (codepoint >= 0x0E34U && codepoint <= 0x0E3AU) ||
           (codepoint >= 0x0E47U && codepoint <= 0x0E4EU) ||
           (codepoint >= 0x1AB0U && codepoint <= 0x1AFFU) ||
           (codepoint >= 0x1DC0U && codepoint <= 0x1DFFU) ||
           (codepoint >= 0x200BU && codepoint <= 0x200FU) ||
           (codepoint >= 0x20D0U && codepoint <= 0x20F0U) ||
           (codepoint >= 0x2060U && codepoint <= 0x2064U) ||
           (codepoint >= 0xFE00U && codepoint <= 0xFE0FU) ||
           (codepoint >= 0xFE20U && codepoint <= 0xFE2FU) || codepoint == 0xFEFFU ||
           (codepoint >= 0x1F3FBU && codepoint <= 0x1F3FFU) ||
           (codepoint >= 0xE0100U && codepoint <= 0xE01EFU);
}

[[nodiscard]] constexpr auto IsWide(char32_t codepoint) noexcept -> bool {
    return (codepoint >= 0x1100U && codepoint <= 0x115FU) ||
           (codepoint >= 0x2E80U && codepoint <= 0x303EU) ||
           (codepoint >= 0x3041U && codepoint <= 0x33FFU) ||
           (codepoint >= 0x3400U && codepoint <= 0x4DBFU) ||
           (codepoint >= 0x4E00U && codepoint <= 0x9FFFU) ||
           (codepoint >= 0xA000U && codepoint <= 0xA4CFU) ||
           (codepoint >= 0xA960U && codepoint <= 0xA97FU) ||
           (codepoint >= 0xAC00U && codepoint <= 0xD7A3U) ||
           (codepoint >= 0xF900U && codepoint <= 0xFAFFU) ||
           (codepoint >= 0xFE10U && codepoint <= 0xFE19U) ||
           (codepoint >= 0xFE30U && codepoint <= 0xFE6FU) ||
           (codepoint >= 0xFF00U && codepoint <= 0xFF60U) ||
           (codepoint >= 0xFFE0U && codepoint <= 0xFFE6U) ||
           (codepoint >= 0x1F300U && codepoint <= 0x1F64FU) ||
           (codepoint >= 0x1F680U && codepoint <= 0x1F6FFU) ||
           (codepoint >= 0x1F900U && codepoint <= 0x1F9FFU) ||
           (codepoint >= 0x20000U && codepoint <= 0x3FFFDU);
}

} // namespace

auto CodepointWidth(char32_t codepoint) noexcept -> std::size_t {
    if (IsZeroWidth(codepoint)) {
        return 0;
    }
    return IsWide(codepoint) ? 2 : 1;
}

auto DisplayWidth(std::string_view text) noexcept -> std::size_t {
    std::size_t width = 0;
    std::size_t offset = 0;
    while (offset < text.size()) {
        width += CodepointWidth(CodepointAt(text, offset));
        offset += CodepointLength(text, offset);
    }
    return width;
}

} // namespace Clavix::Text

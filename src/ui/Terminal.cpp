#include "clavix/ui/Terminal.hpp"

#include <algorithm>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace Clavix::Ui {

using Surface::Color;
using Surface::Size;
using Surface::Style;
using Surface::TextAttribute;

#if defined(_WIN32)

namespace {

constexpr char kEnterAlternateScreen[] = "\x1b[?1049h\x1b[H\x1b[2J";
constexpr char kLeaveAlternateScreen[] = "\x1b[0m\x1b[?25h\x1b[?1049l";
constexpr char kHideCursor[] = "\x1b[?25l";
constexpr char kShowCursor[] = "\x1b[?25h";

/// Quantise a 24-bit colour to the xterm 256-colour cube. Only used when the
/// terminal cannot take truecolor.
auto Quantize256(Color color) -> int {
    const auto distance = [color](std::uint8_t red, std::uint8_t green, std::uint8_t blue) {
        const auto dr = static_cast<int>(red) - static_cast<int>(color.red);
        const auto dg = static_cast<int>(green) - static_cast<int>(color.green);
        const auto db = static_cast<int>(blue) - static_cast<int>(color.blue);
        return dr * dr + dg * dg + db * db;
    };

    // The 6x6x6 cube, plus the 24-step grey ramp which matches greys far better.
    auto best = 16;
    auto bestDistance = distance(0, 0, 0);
    for (auto index = 0; index < 216; ++index) {
        const auto red = static_cast<std::uint8_t>(55 + (index / 36) * 40);
        const auto green = static_cast<std::uint8_t>(55 + ((index / 6) % 6) * 40);
        const auto blue = static_cast<std::uint8_t>(55 + (index % 6) * 40);
        if (const auto candidate = distance(red, green, blue); candidate < bestDistance) {
            bestDistance = candidate;
            best = 16 + index;
        }
    }
    for (auto step = 0; step < 24; ++step) {
        const auto value = static_cast<std::uint8_t>(8 + step * 10);
        if (const auto candidate = distance(value, value, value); candidate < bestDistance) {
            bestDistance = candidate;
            best = 232 + step;
        }
    }

    return best;
}

void AppendColor(std::string& params, const char* prefix, const Color& color, std::uint8_t depth) {
    if (color.isDefault) {
        return;
    }

    if (!params.empty()) {
        params += ';';
    }
    if (depth >= 24U) {
        params += prefix;
        params += "8;2;";
        params += std::to_string(color.red);
        params += ';';
        params += std::to_string(color.green);
        params += ';';
        params += std::to_string(color.blue);
        return;
    }

    params += prefix;
    params += "8;5;";
    params += std::to_string(Quantize256(color));
}

void AppendSgr(std::string& out, const Style& style, std::uint8_t depth) {
    std::string params;
    const auto add = [&params](std::string_view value) {
        if (!params.empty()) {
            params += ';';
        }
        params += value;
    };

    if (style.Has(TextAttribute::Bold)) {
        add("1");
    }
    if (style.Has(TextAttribute::Dim)) {
        add("2");
    }
    if (style.Has(TextAttribute::Italic)) {
        add("3");
    }
    if (style.Has(TextAttribute::Underline)) {
        add("4");
    }
    if (style.Has(TextAttribute::Blink)) {
        add("5");
    }
    if (style.Has(TextAttribute::Reverse)) {
        add("7");
    }
    if (style.Has(TextAttribute::Strikethrough)) {
        add("9");
    }
    AppendColor(params, "38;", style.foreground, depth);
    AppendColor(params, "48;", style.background, depth);

    out += "\x1b[0m";
    if (!params.empty()) {
        out += "\x1b[";
        out += params;
        out += 'm';
    }
}

} // namespace

struct Terminal::Impl {
    HANDLE input{INVALID_HANDLE_VALUE};
    HANDLE output{INVALID_HANDLE_VALUE};
    HANDLE frameEvent{nullptr};
    DWORD savedInputMode{0};
    DWORD savedOutputMode{0};
    bool opened{false};
    std::uint8_t colorDepth{24};
    /// High surrogate waiting for its pair; an IME may split a codepoint across
    /// two key records.
    char32_t pendingHigh{0};

    void Write(std::string_view text) {
        if (output == INVALID_HANDLE_VALUE || text.empty()) {
            return;
        }
        DWORD written = 0;
        WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    }
};

Terminal::Terminal()
    : _impl(std::make_unique<Impl>()) {}

Terminal::~Terminal() {
    Close();
}

auto Terminal::Open() -> bool {
    auto& impl = *_impl;

    impl.input = GetStdHandle(STD_INPUT_HANDLE);
    impl.output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (impl.input == INVALID_HANDLE_VALUE || impl.output == INVALID_HANDLE_VALUE) {
        return false;
    }

    if (GetConsoleMode(impl.input, &impl.savedInputMode) == 0) {
        // Not a console: the editor needs a real one to place cells.
        return false;
    }
    if (GetConsoleMode(impl.output, &impl.savedOutputMode) == 0) {
        return false;
    }

    // Raw input: no line buffering, no echo, no Ctrl-C translation. Mouse and
    // quick-edit stay off so a stray click cannot freeze the editor.
    auto inputMode = impl.savedInputMode;
    inputMode &= ~static_cast<DWORD>(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                                     ENABLE_PROCESSED_INPUT | ENABLE_MOUSE_INPUT |
                                     ENABLE_QUICK_EDIT_MODE);
    inputMode |= ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT;
    if (SetConsoleMode(impl.input, inputMode) == 0) {
        return false;
    }

    auto outputMode = impl.savedOutputMode;
    outputMode |= ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                  DISABLE_NEWLINE_AUTO_RETURN;
    const auto vtEnabled = SetConsoleMode(impl.output, outputMode) != 0;
    impl.colorDepth = vtEnabled ? 24 : 0;

    impl.frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (impl.frameEvent == nullptr) {
        SetConsoleMode(impl.input, impl.savedInputMode);
        return false;
    }

    impl.opened = true;
    impl.Write(kEnterAlternateScreen);
    impl.Write(kHideCursor);
    return true;
}

void Terminal::Close() {
    auto& impl = *_impl;
    if (!impl.opened) {
        return;
    }

    impl.Write(kLeaveAlternateScreen);
    SetConsoleMode(impl.input, impl.savedInputMode);
    SetConsoleMode(impl.output, impl.savedOutputMode);

    if (impl.frameEvent != nullptr) {
        CloseHandle(impl.frameEvent);
        impl.frameEvent = nullptr;
    }
    impl.opened = false;
}

auto Terminal::GetSize() const -> Size {
    const auto& impl = *_impl;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(impl.output, &info) == 0) {
        return Size{.columns = 80, .rows = 24};
    }

    // The visible window, not the scrollback buffer.
    const auto columns = static_cast<std::size_t>(info.srWindow.Right - info.srWindow.Left + 1);
    const auto rows = static_cast<std::size_t>(info.srWindow.Bottom - info.srWindow.Top + 1);
    return Size{.columns = columns, .rows = rows};
}

auto Terminal::ColorDepth() const noexcept -> std::uint8_t {
    return _impl->colorDepth;
}

void Terminal::NotifyFrameReady() {
    if (_impl->frameEvent != nullptr) {
        SetEvent(_impl->frameEvent);
    }
}

auto Terminal::WaitForActivity(std::chrono::milliseconds timeout) -> Activity {
    auto& impl = *_impl;
    HANDLE handles[2] = {impl.input, impl.frameEvent};
    const auto count = (impl.frameEvent != nullptr) ? 2UL : 1UL;

    // Bounded wait: a dead back-end that never closes its endpoint must not
    // freeze the front-end forever. `Idle` lets the caller re-check the seam.
    const auto timeoutMs = static_cast<DWORD>(timeout.count());
    const auto result = WaitForMultipleObjects(count, handles, FALSE, timeoutMs);
    if (result == WAIT_OBJECT_0) {
        return Activity::Input;
    }
    if (count == 2UL && result == WAIT_OBJECT_0 + 1U) {
        return Activity::Frame;
    }
    return Activity::Idle;
}

auto Terminal::ReadInput(bool& resized) -> std::vector<Core::InputEvent> {
    auto& impl = *_impl;
    std::vector<Core::InputEvent> events;

    DWORD pending = 0;
    if (GetNumberOfConsoleInputEvents(impl.input, &pending) == 0 || pending == 0) {
        return events;
    }

    std::vector<INPUT_RECORD> records(static_cast<std::size_t>(pending) + 16U);
    DWORD read = 0;
    if (ReadConsoleInputW(impl.input, records.data(), static_cast<DWORD>(records.size()), &read) ==
        0) {
        return events;
    }

    auto push = [&events](Core::Key kind, std::u32string text = {}) {
        events.push_back(Core::InputEvent{.kind = kind, .text = std::move(text)});
    };

    for (DWORD index = 0; index < read; ++index) {
        const auto& record = records[index];

        if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            resized = true;
            continue;
        }
        if (record.EventType != KEY_EVENT) {
            continue;
        }
        if (record.Event.KeyEvent.bKeyDown == FALSE) {
            continue;
        }

        const auto key = record.Event.KeyEvent.wVirtualKeyCode;
        const auto character = record.Event.KeyEvent.uChar.UnicodeChar;

        switch (key) {
            case VK_ESCAPE:
                push(Core::Key::Escape);
                continue;
            case VK_RETURN:
                push(Core::Key::Enter);
                continue;
            case VK_TAB:
                push(Core::Key::Tab);
                continue;
            case VK_BACK:
                push(Core::Key::Backspace);
                continue;
            case VK_DELETE:
                push(Core::Key::Delete);
                continue;
            case VK_UP:
                push(Core::Key::ArrowUp);
                continue;
            case VK_DOWN:
                push(Core::Key::ArrowDown);
                continue;
            case VK_LEFT:
                push(Core::Key::ArrowLeft);
                continue;
            case VK_RIGHT:
                push(Core::Key::ArrowRight);
                continue;
            case VK_HOME:
                push(Core::Key::Home);
                continue;
            case VK_END:
                push(Core::Key::End);
                continue;
            case VK_PRIOR:
                push(Core::Key::PageUp);
                continue;
            case VK_NEXT:
                push(Core::Key::PageDown);
                continue;
            default:
                break;
        }

        if (character == 0) {
            continue;
        }

        // Control keys arrive as C0 codes; turn them into semantic shortcuts so
        // the core never depends on a terminal's idea of Ctrl-X.
        switch (character) {
            case 0x03:
                push(Core::Key::Copy);
                continue;
            case 0x16:
                push(Core::Key::Paste);
                continue;
            case 0x13:
                push(Core::Key::Save);
                continue;
            case 0x11:
                push(Core::Key::Quit);
                continue;
            case 0x12:
                push(Core::Key::Redo);
                continue;
            case 0x1A:
                push(Core::Key::Undo);
                continue;
            default:
                break;
        }

        const auto unit = static_cast<char32_t>(character);
        if (unit >= 0xD800U && unit <= 0xDBFFU) {
            impl.pendingHigh = unit;
            continue;
        }
        if (unit >= 0xDC00U && unit <= 0xDFFFU) {
            if (impl.pendingHigh != 0) {
                const auto high = impl.pendingHigh - 0xD800U;
                const auto low = unit - 0xDC00U;
                impl.pendingHigh = 0;
                push(Core::Key::Character, std::u32string(1, 0x10000U + (high << 10U) + low));
            }
            continue;
        }

        push(Core::Key::Character, std::u32string(1, unit));
    }

    return events;
}

void Terminal::Present(const Protocol::Frame& frame) {
    auto& impl = *_impl;
    if (!impl.opened) {
        return;
    }

    std::string out;
    out.reserve(4096);

    if (frame.full) {
        out += "\x1b[0m\x1b[2J";
    }

    // Only the rows the back-end says changed are painted; everything else keeps
    // whatever the terminal already shows.
    for (const auto& row : frame.rows) {
        if (row.cells.empty()) {
            continue;
        }

        out += "\x1b[";
        out += std::to_string(static_cast<std::uint32_t>(row.row) + 1U);
        out += ';';
        out += std::to_string(static_cast<std::uint32_t>(row.column) + 1U);
        out += 'H';

        Style current;
        bool styleApplied = false;
        for (const auto& cell : row.cells) {
            // The right half of a wide cluster is already covered by the glyph
            // the terminal drew for its owner.
            if (cell.width == 0) {
                continue;
            }
            if (!styleApplied || !(cell.style == current)) {
                AppendSgr(out, cell.style, impl.colorDepth);
                current = cell.style;
                styleApplied = true;
            }
            out += cell.text;
        }
        out += "\x1b[0m";
    }

    if (frame.cursorVisible) {
        out += "\x1b[";
        out += std::to_string(static_cast<std::uint32_t>(frame.cursor.row) + 1U);
        out += ';';
        out += std::to_string(static_cast<std::uint32_t>(frame.cursor.column) + 1U);
        out += 'H';
        out += kShowCursor;
    } else {
        out += kHideCursor;
    }

    impl.Write(out);
}

#else

struct Terminal::Impl {};

Terminal::Terminal()
    : _impl(std::make_unique<Impl>()) {}
Terminal::~Terminal() = default;

auto Terminal::Open() -> bool { return false; }
void Terminal::Close() {}
auto Terminal::GetSize() const -> Size { return Size{.columns = 80, .rows = 24}; }
auto Terminal::ColorDepth() const noexcept -> std::uint8_t { return 0; }
auto Terminal::WaitForActivity(std::chrono::milliseconds) -> Activity { return Activity::Idle; }
void Terminal::NotifyFrameReady() {}
auto Terminal::ReadInput(bool&) -> std::vector<Core::InputEvent> { return {}; }
void Terminal::Present(const Protocol::Frame&) {}

#endif

} // namespace Clavix::Ui

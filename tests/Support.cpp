#include "Support.hpp"

#include <doctest.h>

#include "clavix/text/Utf8.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace Clavix::Tests {

void CheckList::Record(std::string_view label, bool passed, std::string detail) {
    const std::lock_guard lock{_mutex};
    _checks.push_back(Check{.label = std::string{label}, .passed = passed, .detail = std::move(detail)});
}

auto CheckList::Snapshot() const -> std::vector<Check> {
    const std::lock_guard lock{_mutex};
    return _checks;
}

void Expect(CheckList& checks, std::string_view label, bool passed, const std::string& actual) {
    checks.Record(label, passed, actual);
}

void Verify(const CheckList& checks) {
    for (const auto& check : checks.Snapshot()) {
        const auto message = check.label + " (got '" + check.detail + "')";
        CHECK_MESSAGE(check.passed, message);
    }
}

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

void RunCommand(Core::Session& session, std::string_view command) {
    TypeText(session, Text::DecodeUtf8(command));
    Press(session, Core::Key::Enter);
}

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

void ScreenMirror::Resize(Surface::Size size) {
    columns = size.columns;
    rows = size.rows;
    lines.assign(rows, std::string(columns, ' '));
}

void ScreenMirror::Apply(const Protocol::Frame& frame) {
    // Damage and cursor frames carry no size on the wire; only a full frame
    // (or the local endpoint's always-complete value) resizes the mirror.
    if (frame.size.columns != 0 && frame.size.rows != 0 &&
        (lines.empty() || frame.size.columns != columns || frame.size.rows != rows)) {
        Resize(frame.size);
    }
    if (lines.empty()) {
        return;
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

auto ScreenMirror::Line(std::size_t index) const -> std::string {
    if (index >= lines.size()) {
        return {};
    }
    auto text = lines[index];
    while (!text.empty() && text.back() == ' ') {
        text.pop_back();
    }
    return text;
}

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

auto WaitUntil(Async::Runtime& runtime, const std::function<bool()>& done,
               std::chrono::milliseconds timeout) -> bool {
    return runtime.AwaitSync(([&]() -> asio::awaitable<bool> {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            if (done()) {
                co_return true;
            }
            asio::steady_timer timer{co_await asio::this_coro::executor,
                                     std::chrono::milliseconds(2)};
            co_await timer.async_wait(asio::use_awaitable);
        }
        co_return done();
    })());
}

} // namespace Clavix::Tests

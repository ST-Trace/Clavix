#include "clavix/server/Server.hpp"

#include "clavix/core/Session.hpp"

#include <chrono>
#include <format>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace Clavix::Server {

namespace {

/// Rendering is coalesced: a burst of key presses costs one frame, not one frame
/// per key. 16ms keeps the screen ahead of the eye without batching so hard that
/// typing feels laggy.
constexpr auto kFrameInterval = std::chrono::milliseconds(16);

} // namespace

Server::Server(Async::Runtime& runtime, Protocol::Endpoint& endpoint, Core::Session& session,
               Ops::OpRegistry& registry, Script::Control& script)
    : _runtime(runtime),
      _endpoint(endpoint),
      _session(session),
      _registry(registry),
      _script(script),
      _context{.session = session} {}

void Server::Start() {
    // Every sink below is the back-end's side of the command layer: the session
    // reports facts, and only this class turns them into frames or tree nodes.
    _session.SetViewSink([this](const Core::ViewState& view) {
        _view = view;
        MarkDirty(false);
    });

    _session.SetEditSink([this](std::string label, std::vector<Core::LineEdit> edits,
                                Core::CursorPosition before, Core::CursorPosition after,
                                bool merge) {
        _history.Push(std::move(label), std::move(edits), before, after, merge);
        MarkDirty(false);
    });

    _session.SetUndoHandler([this](bool redo) {
        const auto moved = redo ? _history.Redo(_session.Document())
                                : _history.Undo(_session.Document());
        if (!moved) {
            return false;
        }
        _session.RestoreCursor(*moved);
        MarkDirty(false);
        return true;
    });

    _session.SetOperationInvoker([this](std::string name, std::vector<std::string> args) {
        _runtime.Spawn(Execute(std::move(name), std::move(args)));
    });

    _session.SetQuitHandler([this] {
        // The last frame has to reach the terminal before the endpoint closes,
        // otherwise quitting leaves a stale screen behind.
        PublishFrame(true);
        _endpoint.Close();
    });

    _runtime.Spawn(Loop());
}

auto Server::Loop() -> asio::awaitable<void> {
    for (;;) {
        Protocol::Operation operation;
        try {
            operation = co_await _endpoint.Receive();
        } catch (const std::system_error&) {
            co_return;
        }
        co_await Apply(operation);
    }
}

auto Server::Apply(const Protocol::Operation& operation) -> asio::awaitable<void> {
    switch (operation.kind) {
        case Protocol::OperationKind::Input:
            _session.Dispatch(operation.input);
            break;

        case Protocol::OperationKind::Resize: {
            _viewport = Surface::Size{.columns = operation.columns, .rows = operation.rows};

            // The session keeps the caret inside the scrolling viewport, so it has
            // to know the text area, not the whole screen. The gutter width comes
            // from the same helper the renderer uses, so the two cannot drift.
            const auto gutter = Core::GutterWidth(_view.lines.size(), _renderer.Options().lineNumbers);
            const auto textRows = (_viewport.rows >= 3U) ? _viewport.rows - 2U : _viewport.rows;
            const auto textColumns =
                (_viewport.columns > gutter) ? _viewport.columns - gutter : std::size_t{0};
            _session.SetViewport(textRows, textColumns);

            _fullRepaint = true;
            MarkDirty(true);
            break;
        }

        case Protocol::OperationKind::Execute:
            co_await Execute(operation.name, operation.args);
            break;

        case Protocol::OperationKind::Undo:
            _session.Dispatch(Core::InputEvent{.kind = Core::Key::Undo});
            break;

        case Protocol::OperationKind::Redo:
            _session.Dispatch(Core::InputEvent{.kind = Core::Key::Redo});
            break;

        case Protocol::OperationKind::Quit:
            _session.Dispatch(Core::InputEvent{.kind = Core::Key::Quit});
            break;
    }
}

auto Server::Execute(std::string name, std::vector<std::string> args) -> asio::awaitable<void> {
    if (name.empty()) {
        std::string text = std::format("{} operation(s):", _registry.Size());
        for (const auto& descriptor : _registry.Descriptors()) {
            text += ' ';
            text += descriptor.name;
        }
        text += " | engines: ";
        text += _script.Summary();
        _session.SetStatus(std::move(text));
        MarkDirty(false);
        co_return;
    }

    const auto result = co_await _registry.Invoke(_context, name, args);
    if (!result.ok) {
        _session.SetStatus(std::format("E: {}: {}", name, result.error));
    } else if (!result.value.empty()) {
        _session.SetStatus(result.value);
    } else {
        _session.SetStatus(std::format("{}: ok", name));
    }
    MarkDirty(false);
}

void Server::MarkDirty(bool full) {
    _dirty = true;
    _fullRepaint = _fullRepaint || full;

    if (_flushScheduled) {
        return;
    }
    _flushScheduled = true;
    _runtime.Spawn(Coalesce());
}

auto Server::Coalesce() -> asio::awaitable<void> {
    asio::steady_timer timer{co_await asio::this_coro::executor, kFrameInterval};
    co_await timer.async_wait(asio::use_awaitable);

    _flushScheduled = false;
    if (!_dirty) {
        co_return;
    }
    PublishFrame(_fullRepaint);
}

void Server::PublishFrame(bool full) {
    _dirty = false;
    _fullRepaint = false;

    // The renderer reads the caret from the view, and the operation tree state is
    // only known here, so patch it in before laying out.
    _view.canUndo = _history.CanUndo();
    _view.canRedo = _history.CanRedo();

    const auto damage = _renderer.Render(_view, _viewport);
    _endpoint.Publish(BuildFrame(damage, full));
}

auto Server::BuildFrame(Surface::Rect damage, bool full) -> Protocol::Frame {
    const auto& canvas = _renderer.Canvas();

    Protocol::Frame frame;
    frame.size = canvas.GetSize();
    frame.cursor = _renderer.Cursor();
    frame.cursorVisible = _renderer.CursorVisible();
    frame.sequence = ++_sequence;
    frame.full = full;

    if (!full && damage.IsEmpty()) {
        // Only the caret moved: an empty frame still repositions it.
        return frame;
    }

    const auto area = full ? Surface::Rect{.column = 0,
                                           .row = 0,
                                           .width = frame.size.columns,
                                           .height = frame.size.rows}
                           : damage;

    frame.rows.reserve(area.height);
    for (std::size_t row = area.row; row < area.row + area.height; ++row) {
        Protocol::FrameRow out;
        out.row = static_cast<std::uint16_t>(row);
        out.column = static_cast<std::uint16_t>(area.column);
        out.cells.reserve(area.width);
        for (std::size_t column = area.column; column < area.column + area.width; ++column) {
            out.cells.push_back(
                canvas.GetCell(Surface::Point{.column = column, .row = row}));
        }
        frame.rows.push_back(std::move(out));
    }

    return frame;
}

} // namespace Clavix::Server

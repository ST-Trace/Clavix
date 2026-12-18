#include "clavix/server/Server.hpp"

#include "clavix/core/Session.hpp"

#include <quill/Frontend.h>
#include <quill/LogMacros.h>

#include <chrono>
#include <exception>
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
    // The view sink carries no snapshot; PublishFrame asks the session for the
    // visible window when it actually renders.
    _session.SetViewSink([this] { MarkDirty(false); });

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
        Spawn(Execute(std::move(name), std::move(args)));
    });

    _session.SetQuitHandler([this] {
        // The last frame has to reach the terminal before the endpoint closes,
        // otherwise quitting leaves a stale screen behind.
        PublishFrame(true);
        _endpoint.Close();
    });

    Spawn(Loop());
}

void Server::Spawn(asio::awaitable<void>&& operation) {
    _runtime.Spawn(std::move(operation), [this](std::exception_ptr error) {
        auto* logger = quill::Frontend::get_logger("clavix");
        try {
            std::rethrow_exception(error);
        } catch (const std::exception& exception) {
            LOG_ERROR(logger, "back-end coroutine failed: {}", exception.what());
        } catch (...) {
            LOG_ERROR(logger, "back-end coroutine failed: unknown exception");
        }
        _endpoint.Close();
    });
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

            // The renderer owns the layout split (gutter, bottom rows); the
            // session only needs the resulting text area to keep the caret in
            // view. SetViewport alone does not publish: this handler marks the
            // frame dirty once, at the end.
            const auto textArea =
                _renderer.TextViewport(_viewport, _session.Document().LineCount());
            _session.SetViewport(textArea.rows, textArea.columns);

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

        case Protocol::OperationKind::RequestFull:
            MarkDirty(true);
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
    Spawn(Coalesce());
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

    // A fresh windowed snapshot at paint time (no stored copy, never the whole
    // document), completed with the operation tree state that only the server
    // knows, then handed to the renderer.
    auto view = _session.Snapshot();
    view.canUndo = _history.CanUndo();
    view.canRedo = _history.CanRedo();

    const auto damage = _renderer.Render(view, _viewport);
    _endpoint.Publish(BuildFrame(damage, full));
}

auto Server::BuildFrame(Surface::Rect damage, bool full) -> Protocol::Frame {
    const auto& canvas = _renderer.Canvas();

    Protocol::Frame frame;
    frame.size = canvas.GetSize();
    frame.cursor = _renderer.Cursor();
    frame.cursorVisible = _renderer.CursorVisible();
    frame.sequence = ++_sequence;
    frame.epoch = _endpoint.Epoch();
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

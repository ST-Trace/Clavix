#pragma once

#include <asio.hpp>

#include <cstdint>
#include <optional>

#include "clavix/async/Runtime.hpp"
#include "clavix/core/History.hpp"
#include "clavix/core/Renderer.hpp"
#include "clavix/ops/Registry.hpp"
#include "clavix/protocol/Endpoint.hpp"
#include "clavix/protocol/Operation.hpp"
#include "clavix/script/Control.hpp"

namespace Clavix::Core {
class Session;
}

namespace Clavix::Server {

/// The back-end.
///
/// Owns the document, the operation tree and the renderer, and answers operations
/// that arrive on the endpoint. Everything here runs on the engine strand, so
/// there is no locking anywhere in this class.
///
/// The loop is deliberately one-directional: an operation comes in, state changes,
/// and at most one frame goes out. Rendering is coalesced on a short timer, so a
/// burst of key presses costs one frame instead of one frame per key.
class Server {
public:
    Server(Async::Runtime& runtime, Protocol::Endpoint& endpoint, Core::Session& session,
           Ops::OpRegistry& registry, Script::Control& script);

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /// Attach the session sinks and start consuming operations on the strand.
    void Start();

private:
    auto Loop() -> asio::awaitable<void>;
    auto Apply(const Protocol::Operation& operation) -> asio::awaitable<void>;
    auto Execute(std::string name, std::vector<std::string> args) -> asio::awaitable<void>;
    auto Coalesce() -> asio::awaitable<void>;
    /// Spawn a back-end coroutine with an error sink: a throw is logged and
    /// closes the endpoint instead of reaching `std::terminate`.
    void Spawn(asio::awaitable<void>&& operation);
    void MarkDirty(bool full);
    void PublishFrame(bool full);
    auto BuildFrame(Surface::Rect damage, bool full) -> Protocol::Frame;

    Async::Runtime& _runtime;
    Protocol::Endpoint& _endpoint;
    Core::Session& _session;
    Ops::OpRegistry& _registry;
    Script::Control& _script;
    Core::Renderer _renderer;
    Core::History _history;
    Ops::OpContext _context;
    Surface::Size _viewport{};
    bool _dirty{false};
    bool _fullRepaint{true};
    bool _flushScheduled{false};
    std::uint32_t _sequence{0};
};

} // namespace Clavix::Server

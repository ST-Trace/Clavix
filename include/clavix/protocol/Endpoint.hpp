#pragma once

#include <asio.hpp>

#include <cstdint>
#include <functional>
#include <optional>

#include "clavix/protocol/Frame.hpp"
#include "clavix/protocol/Operation.hpp"

namespace Clavix::Protocol {

/// Generate a fresh session epoch: mixed from the clock, a random device and a
/// per-process counter so it changes across restarts and never collides within
/// one. Non-zero by construction.
[[nodiscard]] auto MakeEpoch() -> std::uint64_t;

/// The seam between the two halves of the editor.
///
/// The front-end and the back-end only ever see "send an operation, receive a
/// frame". A pure interface keeps them blind to whether both halves share a
/// process (`MemoryEndpoint`) or talk over a byte stream (`StreamEndpoint`).
///
/// Threading contract:
///   * Send() and TakeFrame() may be called from the front-end thread;
///   * Receive() and Publish() are called from the engine strand;
///   * every member is safe to call from either side.
class Endpoint {
public:
    using Executor = asio::any_io_executor;

    virtual ~Endpoint() = default;

    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;

    /// Front-end -> back-end. Never blocks: a full queue drops the operation and
    /// reports false, which is better than stalling the terminal.
    virtual auto Send(const Operation& operation) -> bool = 0;

    /// Back-end side of Send(): resolves with the next operation, or throws
    /// `asio::system_error` once the endpoint is closed.
    [[nodiscard]] virtual auto Receive() -> asio::awaitable<Operation> = 0;

    /// Wake the front-end out of its wait. Called from the engine strand.
    virtual void SetFrameReadyHandler(std::function<void()> handler) = 0;

    /// Back-end -> front-end. Replaces any frame the front-end has not taken yet:
    /// only the newest frame is worth painting.
    virtual void Publish(Frame frame) = 0;

    /// Front-end side of Publish(). Returns an empty optional when no new frame
    /// has arrived since the last call.
    [[nodiscard]] virtual auto TakeFrame() -> std::optional<Frame> = 0;

    /// Stop accepting work. Both sides observe it: Receive() throws, Send() fails.
    virtual void Close() = 0;

    [[nodiscard]] virtual auto IsClosed() const noexcept -> bool = 0;
    [[nodiscard]] virtual auto PublishedCount() const noexcept -> std::uint64_t = 0;

    /// Identity of the back-end session, generated when the back-end endpoint
    /// starts. Written into `Welcome` and stamped into every frame; a different
    /// epoch tells the front-end its screen belongs to a dead session.
    [[nodiscard]] virtual auto Epoch() const noexcept -> std::uint64_t = 0;

protected:
    Endpoint() = default;
};

} // namespace Clavix::Protocol

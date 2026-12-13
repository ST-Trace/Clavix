#pragma once

#include <asio.hpp>
#include <asio/concurrent_channel.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>

#include "clavix/protocol/Frame.hpp"
#include "clavix/protocol/Operation.hpp"

namespace Clavix::Protocol {

/// The seam between the two halves of the editor.
///
/// Today both halves live in one process, so the endpoint is a thread-safe queue
/// plus a latest-frame mailbox. That is deliberate: the front-end code only ever
/// sees "send an operation, receive a frame", so a pipe or socket implementation
/// (msgpack on the wire) can be dropped in later without touching either side.
///
/// Threading contract:
///   * Send() and TakeFrame() may be called from the front-end thread;
///   * Receive() and Publish() are called from the engine strand;
///   * every member is safe to call from either side.
class Endpoint {
public:
    using Executor = asio::any_io_executor;

    explicit Endpoint(Executor executor, std::size_t capacity = 1024);

    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;

    /// Front-end -> back-end. Never blocks: a full queue drops the operation and
    /// reports false, which is better than stalling the terminal.
    auto Send(const Operation& operation) -> bool;

    /// Back-end side of Send(): resolves with the next operation, or throws
    /// `asio::system_error` once the endpoint is closed.
    [[nodiscard]] auto Receive() -> asio::awaitable<Operation>;

    /// Wake the front-end out of its wait. Called from the engine strand.
    void SetFrameReadyHandler(std::function<void()> handler);

    /// Back-end -> front-end. Replaces any frame the front-end has not taken yet:
    /// only the newest frame is worth painting.
    void Publish(Frame frame);

    /// Front-end side of Publish(). Returns an empty optional when no new frame
    /// has arrived since the last call.
    [[nodiscard]] auto TakeFrame() -> std::optional<Frame>;

    /// Stop accepting work. Both sides observe it: Receive() throws, Send() fails.
    void Close();

    [[nodiscard]] auto IsClosed() const noexcept -> bool { return _closed; }
    [[nodiscard]] auto PublishedCount() const noexcept -> std::uint64_t { return _published; }

private:
    using Channel = asio::concurrent_channel<void(asio::error_code, Operation)>;

    Channel _operations;
    mutable std::mutex _frameMutex;
    Frame _latest{};
    bool _hasFrame{false};
    std::function<void()> _onFrameReady;
    std::uint64_t _published{0};
    bool _closed{false};
};

} // namespace Clavix::Protocol

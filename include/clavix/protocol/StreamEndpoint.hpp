#pragma once

#include "clavix/protocol/Codec.hpp"
#include "clavix/protocol/Endpoint.hpp"
#include "clavix/protocol/Framing.hpp"
#include "clavix/protocol/Message.hpp"

#include <asio.hpp>
#include <asio/concurrent_channel.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

namespace Clavix::Protocol {

/// Which end of a stream connection this endpoint is. The front-end speaks
/// first (Hello) and reads frames; the back-end answers the handshake and
/// reads operations.
enum class EndpointRole : std::uint8_t {
    Client,
    Server,
};

/// The seam over any bidirectional asio byte stream (a pipe pair, a socket).
///
/// On connect the two ends negotiate the protocol version once (`Hello` /
/// `Welcome` / `Refuse`); after that every Operation and Frame is encoded with
/// `Codec` and written with `Framing`'s 16-byte header. `Send` / `Publish` stay
/// non-blocking by queueing into a bounded outbound channel that one writer
/// coroutine drains, and the reader coroutine feeds the operation channel or
/// the latest-frame mailbox.
template <typename Stream>
class StreamEndpoint final : public Endpoint {
public:
    StreamEndpoint(Stream stream, EndpointRole role, std::size_t capacity = 1024);
    ~StreamEndpoint() override;

    StreamEndpoint(const StreamEndpoint&) = delete;
    StreamEndpoint& operator=(const StreamEndpoint&) = delete;

    auto Send(const Operation& operation) -> bool override;
    [[nodiscard]] auto Receive() -> asio::awaitable<Operation> override;
    void SetFrameReadyHandler(std::function<void()> handler) override;
    void Publish(Frame frame) override;
    [[nodiscard]] auto TakeFrame() -> std::optional<Frame> override;
    void Close() override;
    [[nodiscard]] auto IsClosed() const noexcept -> bool override;
    [[nodiscard]] auto PublishedCount() const noexcept -> std::uint64_t override;
    [[nodiscard]] auto Epoch() const noexcept -> std::uint64_t override;
    [[nodiscard]] auto Role() const noexcept -> EndpointRole;

private:
    using OutboundChannel = asio::concurrent_channel<void(asio::error_code, Message)>;
    using InboundChannel = asio::concurrent_channel<void(asio::error_code, Operation)>;

    struct State : std::enable_shared_from_this<State> {
        State(Stream stream, EndpointRole role, std::size_t capacity);

        auto Send(const Operation& operation) -> bool;
        void SetFrameReadyHandler(std::function<void()> handler);
        void Publish(Frame frame);
        [[nodiscard]] auto TakeFrame() -> std::optional<Frame>;
        void Close();
        [[nodiscard]] auto IsClosed() const noexcept -> bool;
        [[nodiscard]] auto PublishedCount() const noexcept -> std::uint64_t;
        [[nodiscard]] auto Epoch() const noexcept -> std::uint64_t;

        void DeliverFrame(Frame frame);
        [[nodiscard]] auto Handshake() -> asio::awaitable<bool>;
        static auto Run(std::shared_ptr<State> state) -> asio::awaitable<void>;
        static auto ReadLoop(std::shared_ptr<State> state) -> asio::awaitable<void>;
        static auto WriteLoop(std::shared_ptr<State> state) -> asio::awaitable<void>;

        EndpointRole role;
        Stream stream;
        asio::any_io_executor executor;
        OutboundChannel outbound;
        InboundChannel inbound;

        mutable std::mutex frameMutex;
        Frame latest{};
        bool hasFrame{false};
        std::function<void()> onFrameReady;
        std::atomic<std::uint64_t> published{0};
        std::atomic<bool> closed{false};
        std::atomic<std::uint64_t> sessionEpoch;
    };

    static void Start(std::shared_ptr<State> state);

    std::shared_ptr<State> _state;
};

template <typename Stream>
StreamEndpoint<Stream>::State::State(Stream stream, EndpointRole role, std::size_t capacity)
    : role(role),
      stream(std::move(stream)),
      executor(asio::make_strand(this->stream.get_executor())),
      outbound(executor, capacity),
      inbound(executor, capacity),
      sessionEpoch(role == EndpointRole::Server ? MakeEpoch() : std::uint64_t{0}) {}

template <typename Stream>
auto StreamEndpoint<Stream>::State::Send(const Operation& operation) -> bool {
    if (closed.load()) {
        return false;
    }
    auto encoded = EncodeOperation(operation);
    if (!encoded) {
        return false;
    }
    return outbound.try_send(asio::error_code{}, std::move(*encoded));
}

template <typename Stream>
void StreamEndpoint<Stream>::State::SetFrameReadyHandler(std::function<void()> handler) {
    std::scoped_lock lock{frameMutex};
    onFrameReady = std::move(handler);
}

template <typename Stream>
void StreamEndpoint<Stream>::State::Publish(Frame frame) {
    if (closed.load()) {
        return;
    }
    auto encoded = EncodeFrame(frame);
    if (!encoded) {
        return;
    }
    (void)outbound.try_send(asio::error_code{}, std::move(*encoded));
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::TakeFrame() -> std::optional<Frame> {
    std::scoped_lock lock{frameMutex};
    if (!hasFrame) {
        return std::nullopt;
    }
    hasFrame = false;
    return std::move(latest);
}

template <typename Stream>
void StreamEndpoint<Stream>::State::Close() {
    if (closed.exchange(true)) {
        return;
    }
    outbound.close();
    inbound.close();
    // Close the stream on its own strand so the read/write operations are not
    // torn down from an unrelated thread.
    auto self = this->shared_from_this();
    asio::post(executor, [self] {
        asio::error_code error;
        self->stream.close(error);
    });
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::IsClosed() const noexcept -> bool {
    return closed.load();
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::PublishedCount() const noexcept -> std::uint64_t {
    return published.load();
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::Epoch() const noexcept -> std::uint64_t {
    return sessionEpoch.load();
}

template <typename Stream>
void StreamEndpoint<Stream>::State::DeliverFrame(Frame frame) {
    std::function<void()> notify;
    {
        std::scoped_lock lock{frameMutex};
        if (closed.load()) {
            return;
        }
        latest = std::move(frame);
        hasFrame = true;
        published.fetch_add(1U);
        notify = onFrameReady;
    }
    if (notify) {
        notify();
    }
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::Handshake() -> asio::awaitable<bool> {
    if (role == EndpointRole::Server) {
        auto incoming = co_await ReadMessage(stream, Direction::ClientToServer);
        if (!incoming || incoming->type != TypeOf(MessageType::Hello)) {
            co_return false;
        }
        auto hello = DecodeHello(*incoming);
        if (!hello) {
            co_return false;
        }
        const auto negotiated = Negotiate(*hello);
        if (!negotiated.accepted) {
            (void)co_await WriteMessage(stream, Direction::ServerToClient,
                                        EncodeRefuse(negotiated.refuse));
            co_return false;
        }
        const auto welcome = EncodeWelcome(
            Welcome{.version = negotiated.version, .epoch = sessionEpoch.load()});
        co_return (co_await WriteMessage(stream, Direction::ServerToClient, welcome)).has_value();
    }

    const auto helloWritten =
        co_await WriteMessage(stream, Direction::ClientToServer, EncodeHello(Hello{}));
    if (!helloWritten) {
        co_return false;
    }
    auto incoming = co_await ReadMessage(stream, Direction::ServerToClient);
    if (!incoming || incoming->type != TypeOf(MessageType::Welcome)) {
        co_return false;
    }
    auto welcome = DecodeWelcome(*incoming);
    if (!welcome || welcome->version != kProtocolVersion) {
        co_return false;
    }
    sessionEpoch.store(welcome->epoch);
    co_return true;
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::Run(std::shared_ptr<State> state) -> asio::awaitable<void> {
    if (!(co_await state->Handshake())) {
        state->Close();
        co_return;
    }
    const auto executor = state->executor;
    asio::co_spawn(executor, WriteLoop(state), [state](std::exception_ptr error) {
        if (error) {
            state->Close();
        }
    });
    co_await ReadLoop(state);
    state->Close();
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::ReadLoop(std::shared_ptr<State> state)
    -> asio::awaitable<void> {
    const auto expected = (state->role == EndpointRole::Server) ? Direction::ClientToServer
                                                                : Direction::ServerToClient;
    for (;;) {
        auto incoming = co_await ReadMessage(state->stream, expected);
        if (!incoming) {
            state->Close();
            co_return;
        }

        if (state->role == EndpointRole::Server) {
            auto operation = DecodeOperation(*incoming);
            if (!operation) {
                if (operation.error().kind == CodecErrorKind::UnknownType &&
                    UnknownAction(incoming->type) == UnknownTypeAction::Ignore) {
                    continue;
                }
                state->Close();
                co_return;
            }
            asio::error_code error;
            co_await state->inbound.async_send(asio::error_code{}, std::move(*operation),
                                               asio::redirect_error(asio::use_awaitable, error));
            if (error) {
                state->Close();
                co_return;
            }
        } else {
            auto frame = DecodeFrame(*incoming);
            if (!frame) {
                if (frame.error().kind == CodecErrorKind::UnknownType &&
                    UnknownAction(incoming->type) == UnknownTypeAction::Ignore) {
                    continue;
                }
                state->Close();
                co_return;
            }
            state->DeliverFrame(std::move(*frame));
        }
    }
}

template <typename Stream>
auto StreamEndpoint<Stream>::State::WriteLoop(std::shared_ptr<State> state)
    -> asio::awaitable<void> {
    const auto direction = (state->role == EndpointRole::Client) ? Direction::ClientToServer
                                                                 : Direction::ServerToClient;
    for (;;) {
        auto [error, message] =
            co_await state->outbound.async_receive(asio::as_tuple(asio::use_awaitable));
        if (error) {
            state->Close();
            co_return;
        }
        if (!(co_await WriteMessage(state->stream, direction, message))) {
            state->Close();
            co_return;
        }
    }
}

template <typename Stream>
void StreamEndpoint<Stream>::Start(std::shared_ptr<State> state) {
    const auto executor = state->executor;
    asio::co_spawn(executor, State::Run(state), [state](std::exception_ptr error) {
        if (error) {
            state->Close();
        }
    });
}

template <typename Stream>
StreamEndpoint<Stream>::StreamEndpoint(Stream stream, EndpointRole role, std::size_t capacity)
    : _state(std::make_shared<State>(std::move(stream), role, capacity)) {
    Start(_state);
}

template <typename Stream>
StreamEndpoint<Stream>::~StreamEndpoint() {
    Close();
}

template <typename Stream>
auto StreamEndpoint<Stream>::Send(const Operation& operation) -> bool {
    return _state->Send(operation);
}

template <typename Stream>
auto StreamEndpoint<Stream>::Receive() -> asio::awaitable<Operation> {
    auto state = _state;
    auto [error, operation] =
        co_await state->inbound.async_receive(asio::as_tuple(asio::use_awaitable));
    if (error) {
        throw asio::system_error{error};
    }
    co_return operation;
}

template <typename Stream>
void StreamEndpoint<Stream>::SetFrameReadyHandler(std::function<void()> handler) {
    _state->SetFrameReadyHandler(std::move(handler));
}

template <typename Stream>
void StreamEndpoint<Stream>::Publish(Frame frame) {
    _state->Publish(std::move(frame));
}

template <typename Stream>
auto StreamEndpoint<Stream>::TakeFrame() -> std::optional<Frame> {
    return _state->TakeFrame();
}

template <typename Stream>
void StreamEndpoint<Stream>::Close() {
    _state->Close();
}

template <typename Stream>
auto StreamEndpoint<Stream>::IsClosed() const noexcept -> bool {
    return _state->IsClosed();
}

template <typename Stream>
auto StreamEndpoint<Stream>::PublishedCount() const noexcept -> std::uint64_t {
    return _state->PublishedCount();
}

template <typename Stream>
auto StreamEndpoint<Stream>::Epoch() const noexcept -> std::uint64_t {
    return _state->Epoch();
}

template <typename Stream>
auto StreamEndpoint<Stream>::Role() const noexcept -> EndpointRole {
    return _state->role;
}

} // namespace Clavix::Protocol

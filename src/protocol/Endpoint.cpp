#include "clavix/protocol/Endpoint.hpp"

#include <system_error>
#include <utility>

namespace Clavix::Protocol {

Endpoint::Endpoint(Executor executor, std::size_t capacity)
    : _operations(std::move(executor), capacity) {}

auto Endpoint::Send(const Operation& operation) -> bool {
    if (_closed) {
        return false;
    }
    return _operations.try_send(asio::error_code{}, operation);
}

auto Endpoint::Receive() -> asio::awaitable<Operation> {
    auto [error, operation] = co_await _operations.async_receive(asio::as_tuple(asio::use_awaitable));
    if (error) {
        throw asio::system_error{error};
    }
    co_return operation;
}

void Endpoint::SetFrameReadyHandler(std::function<void()> handler) {
    std::scoped_lock lock{_frameMutex};
    _onFrameReady = std::move(handler);
}

void Endpoint::Publish(Frame frame) {
    std::function<void()> notify;
    {
        std::scoped_lock lock{_frameMutex};
        _latest = std::move(frame);
        _hasFrame = true;
        ++_published;
        notify = _onFrameReady;
    }
    if (notify) {
        notify();
    }
}

auto Endpoint::TakeFrame() -> std::optional<Frame> {
    std::scoped_lock lock{_frameMutex};
    if (!_hasFrame) {
        return std::nullopt;
    }
    _hasFrame = false;
    return std::move(_latest);
}

void Endpoint::Close() {
    if (_closed) {
        return;
    }
    _closed = true;
    _operations.close();
}

} // namespace Clavix::Protocol

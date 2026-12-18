#include "clavix/protocol/MemoryEndpoint.hpp"

#include <system_error>
#include <utility>

namespace Clavix::Protocol {

MemoryEndpoint::MemoryEndpoint(Executor executor, std::size_t capacity)
    : _operations(std::move(executor), capacity), _epoch(MakeEpoch()) {}

auto MemoryEndpoint::Send(const Operation& operation) -> bool {
    if (_closed.load()) {
        return false;
    }
    return _operations.try_send(asio::error_code{}, operation);
}

auto MemoryEndpoint::Receive() -> asio::awaitable<Operation> {
    auto [error, operation] = co_await _operations.async_receive(asio::as_tuple(asio::use_awaitable));
    if (error) {
        throw asio::system_error{error};
    }
    co_return operation;
}

void MemoryEndpoint::SetFrameReadyHandler(std::function<void()> handler) {
    std::scoped_lock lock{_frameMutex};
    _onFrameReady = std::move(handler);
}

void MemoryEndpoint::Publish(Frame frame) {
    if (_closed.load()) {
        return;
    }
    std::function<void()> notify;
    {
        std::scoped_lock lock{_frameMutex};
        _latest = std::move(frame);
        _hasFrame = true;
        _published.fetch_add(1U);
        notify = _onFrameReady;
    }
    if (notify) {
        notify();
    }
}

auto MemoryEndpoint::TakeFrame() -> std::optional<Frame> {
    std::scoped_lock lock{_frameMutex};
    if (!_hasFrame) {
        return std::nullopt;
    }
    _hasFrame = false;
    return std::move(_latest);
}

void MemoryEndpoint::Close() {
    if (_closed.exchange(true)) {
        return;
    }
    _operations.close();
}

auto MemoryEndpoint::IsClosed() const noexcept -> bool {
    return _closed.load();
}

auto MemoryEndpoint::PublishedCount() const noexcept -> std::uint64_t {
    return _published.load();
}

auto MemoryEndpoint::Epoch() const noexcept -> std::uint64_t {
    return _epoch;
}

} // namespace Clavix::Protocol

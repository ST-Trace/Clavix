#pragma once

#include <asio/concurrent_channel.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>

#include "clavix/protocol/Endpoint.hpp"
#include "clavix/protocol/Frame.hpp"
#include "clavix/protocol/Operation.hpp"

namespace Clavix::Protocol {

/// In-process endpoint: a thread-safe operation queue plus a latest-frame
/// mailbox. No encoding is involved; it exists so both halves can be wired in
/// one process and is the reference behaviour of the seam.
class MemoryEndpoint final : public Endpoint {
public:
    explicit MemoryEndpoint(Executor executor, std::size_t capacity = 1024);
    ~MemoryEndpoint() override = default;

    auto Send(const Operation& operation) -> bool override;
    [[nodiscard]] auto Receive() -> asio::awaitable<Operation> override;
    void SetFrameReadyHandler(std::function<void()> handler) override;
    void Publish(Frame frame) override;
    [[nodiscard]] auto TakeFrame() -> std::optional<Frame> override;
    void Close() override;
    [[nodiscard]] auto IsClosed() const noexcept -> bool override;
    [[nodiscard]] auto PublishedCount() const noexcept -> std::uint64_t override;
    [[nodiscard]] auto Epoch() const noexcept -> std::uint64_t override;

private:
    using Channel = asio::concurrent_channel<void(asio::error_code, Operation)>;

    Channel _operations;
    mutable std::mutex _frameMutex;
    Frame _latest{};
    bool _hasFrame{false};
    std::function<void()> _onFrameReady;
    std::atomic<std::uint64_t> _published{0};
    std::atomic<bool> _closed{false};
    std::uint64_t _epoch;
};

} // namespace Clavix::Protocol

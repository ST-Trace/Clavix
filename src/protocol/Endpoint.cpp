#include "clavix/protocol/Endpoint.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>

namespace Clavix::Protocol {

namespace {

constexpr std::uint64_t kGoldenRatio = 0x9E3779B97F4A7C15ULL;

} // namespace

auto MakeEpoch() -> std::uint64_t {
    static std::atomic<std::uint64_t> counter{0};

    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::system_clock::now().time_since_epoch().count());
    std::random_device device;
    const auto random =
        (static_cast<std::uint64_t>(device()) << 32U) ^ static_cast<std::uint64_t>(device());
    const auto salt = counter.fetch_add(1U, std::memory_order_relaxed) + 1U;

    const auto epoch = ticks ^ random ^ (salt * kGoldenRatio);
    return (epoch == 0) ? kGoldenRatio : epoch;
}

} // namespace Clavix::Protocol

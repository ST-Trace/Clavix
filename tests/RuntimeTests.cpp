#include "Support.hpp"

#include <doctest.h>

#include <atomic>
#include <chrono>
#include <exception>
#include <format>
#include <stdexcept>
#include <string>

namespace Clavix::Tests {

namespace {

void RunRuntimeChecks(Async::Runtime& runtime, CheckList& checks) {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    std::atomic<bool> reported{false};
    std::atomic<bool> ran{false};
    std::string message;

    auto thrower = []() -> asio::awaitable<void> {
        asio::steady_timer timer{co_await asio::this_coro::executor,
                                 std::chrono::milliseconds(1)};
        co_await timer.async_wait(asio::use_awaitable);
        throw std::runtime_error("spawn boom");
    };

    runtime.Spawn(thrower(), [&](std::exception_ptr error) {
        try {
            std::rethrow_exception(error);
        } catch (const std::exception& exception) {
            message = exception.what();
        }
        reported.store(true);
    });

    const auto reportedInTime = WaitUntil(runtime, [&] { return reported.load(); });
    expect("runtime: a throwing spawned coroutine is reported, not fatal",
           reportedInTime && message == "spawn boom",
           std::format("reported={} message='{}'", reported.load(), message));

    runtime.Spawn([&]() -> asio::awaitable<void> {
        ran.store(true);
        co_return;
    }());
    const auto ranInTime = WaitUntil(runtime, [&] { return ran.load(); });
    expect("runtime: the strand keeps running after a failed coroutine", ranInTime,
           ranInTime ? "ran" : "strand stalled");
}

} // namespace

TEST_SUITE("runtime") {
TEST_CASE("a throwing spawned coroutine is reported, not fatal") {
    Async::Runtime runtime;
    CheckList checks;
    RunRuntimeChecks(runtime, checks);
    Verify(checks);
}
}
} // namespace Clavix::Tests

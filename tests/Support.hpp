#pragma once

#include "clavix/async/Runtime.hpp"
#include "clavix/core/History.hpp"
#include "clavix/core/Session.hpp"
#include "clavix/ops/Registry.hpp"
#include "clavix/protocol/Endpoint.hpp"
#include "clavix/surface/Canvas.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Clavix::Tests {

/// One expectation recorded inside a coroutine.
///
/// doctest keeps its assertion context in thread-local storage, and the
/// coroutine bodies run on the engine strand rather than on the thread that
/// owns the test case. A coroutine therefore records its results here (thread
/// safe), and the test case replays them through Verify() after AwaitSync()
/// returns -- every doctest assertion then runs on the test thread, where the
/// context lives.
struct Check {
    std::string label;
    bool passed{false};
    std::string detail;
};

class CheckList {
public:
    void Record(std::string_view label, bool passed, std::string detail);

    /// Copy the results so far. Only meaningful after the coroutine finished.
    [[nodiscard]] auto Snapshot() const -> std::vector<Check>;

private:
    mutable std::mutex _mutex;
    std::vector<Check> _checks;
};

/// Record one expectation. Safe from the engine strand.
void Expect(CheckList& checks, std::string_view label, bool passed, const std::string& actual);

/// Replay the recorded expectations as doctest assertions on the calling thread.
void Verify(const CheckList& checks);

void Press(Core::Session& session, Core::Key kind);
void TypeText(Core::Session& session, std::u32string_view text);

/// Type a `:` command and press enter.
void RunCommand(Core::Session& session, std::string_view command);

/// Poll a condition on the strand, yielding so detached coroutines can run.
auto WaitFor(const std::function<bool()>& predicate) -> asio::awaitable<bool>;

/// Exercise the op layer through its coroutine interface -- exactly the way a
/// script runtime will call it -- and return the text read back.
auto ExerciseOps(Ops::OpRegistry& registry, Core::Session& session) -> asio::awaitable<std::string>;

/// Wire a session to an operation tree the way the back-end does, minus the
/// coroutines. Used by the history tests so undo goes through the real key path.
void AttachHistory(Core::Session& session, Core::History& history);

/// A dumb front-end: apply frames to a grid of characters so assertions can
/// read what a user would see. ASCII only -- wide clusters occupy one slot
/// here, which is enough to check layout, not glyph shaping.
struct ScreenMirror {
    std::size_t columns{0};
    std::size_t rows{0};
    std::vector<std::string> lines;

    void Resize(Surface::Size size);
    void Apply(const Protocol::Frame& frame);
    [[nodiscard]] auto Line(std::size_t index) const -> std::string;
};

auto WaitForFrame(Protocol::Endpoint& endpoint, std::uint32_t minimumSequence)
    -> asio::awaitable<std::optional<Protocol::Frame>>;

auto WaitUntil(Async::Runtime& runtime, const std::function<bool()>& done,
               std::chrono::milliseconds timeout = std::chrono::seconds(5)) -> bool;

} // namespace Clavix::Tests

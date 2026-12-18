#include "Support.hpp"

#include <doctest.h>

#include "clavix/ops/Registry.hpp"
#include "clavix/protocol/MemoryEndpoint.hpp"
#include "clavix/script/Control.hpp"
#include "clavix/server/Server.hpp"

#include <format>
#include <string>

namespace Clavix::Tests {

namespace {

// Command layer: drive the back-end through the endpoint the way a front-end
// does, and rebuild the screen from the frames it publishes.
//
// Plain function on purpose: it blocks on the engine with AwaitSync(), which is
// only legal off the strand. A coroutine here would deadlock against itself.
void RunCommandLayerChecks(Async::Runtime& runtime, Ops::OpRegistry& registry,
                           Script::Control& script, CheckList& checks) {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    Core::Session session{runtime, {}};
    Protocol::MemoryEndpoint endpoint{runtime.Context().get_executor()};
    Server::Server backend{runtime, endpoint, session, registry, script};
    backend.Start();

    ScreenMirror mirror;
    std::uint32_t seen = 0;
    bool epochOk = endpoint.Epoch() != 0;
    const auto epoch = endpoint.Epoch();
    auto pump = [&](std::uint32_t count) {
        for (std::uint32_t index = 0; index < count; ++index) {
            auto frame = runtime.AwaitSync(WaitForFrame(endpoint, seen + 1U));
            if (!frame) {
                return false;
            }
            seen = frame->sequence;
            epochOk = epochOk && frame->epoch == epoch;
            mirror.Apply(*frame);
        }
        return true;
    };

    // Consume frames until what is on screen matches. Frames are coalesced on
    // purpose, so counting them would test the timer instead of the pipeline.
    auto pumpUntil = [&](const std::function<bool()>& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            auto frame = runtime.AwaitSync(WaitForFrame(endpoint, seen + 1U));
            if (!frame) {
                return done();
            }
            seen = frame->sequence;
            epochOk = epochOk && frame->epoch == epoch;
            mirror.Apply(*frame);
        } while (!done() && std::chrono::steady_clock::now() < deadline);
        return done();
    };

    // Layout is decided by the back-end: the front-end only reports a size.
    endpoint.Send(Protocol::Operation::MakeResize(12, 40, 24));
    const bool sized = pump(1);
    expect("command: a resize yields a full frame sized by the request",
           sized && mirror.columns == 40 && mirror.rows == 12 && !mirror.lines.empty(),
           std::format("{}x{}", mirror.columns, mirror.rows));
    expect("endpoint: every frame carries the back-end epoch", epochOk,
           std::format("epoch={}", epoch));

    // Typing goes through exactly the same door a remote client would use.
    endpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"i"}));
    endpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"h"}));
    endpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"i"}));

    const bool typed = pumpUntil(
        [&] { return session.Text() == "hi" && mirror.Line(0) == "1 hi"; });
    expect("command: keys typed through the endpoint reach the document",
           typed && mirror.Line(0) == "1 hi" && session.Text() == "hi",
           std::format("line0='{}' text='{}'", mirror.Line(0), session.Text()));

    expect("command: the status row is rendered by the back-end",
           mirror.Line(10).find("INSERT") != std::string::npos,
           mirror.Line(10));

    // Operations are invocable over the same channel: this is the scripting door.
    endpoint.Send(Protocol::Operation::MakeExecute("editor.text", {}));
    const bool executed = pumpUntil([&] { return mirror.Line(11) == "hi"; });
    expect("command: :op executes through the operation registry",
           executed && mirror.Line(11) == "hi", mirror.Line(11));

    endpoint.Send(Protocol::Operation::MakeExecute(std::string{}, {}));
    const bool listed =
        pumpUntil([&] { return mirror.Line(11).find("7 operation(s)") != std::string::npos; });
    expect("command: an empty operation name lists the catalogue",
           listed && mirror.Line(11).find("7 operation(s)") != std::string::npos,
           mirror.Line(11));

    // A frame that only moves the caret still has to arrive.
    const auto before = seen;
    endpoint.Send(Protocol::Operation::MakeSimple(Protocol::OperationKind::Redo));
    expect("command: redo with nothing to redo still publishes a frame",
           pump(1) && seen == before + 1U, std::format("seq {} -> {}", before, seen));

    endpoint.Send(Protocol::Operation::MakeSimple(Protocol::OperationKind::Quit));
    expect("command: quitting closes the endpoint", pump(1) && endpoint.IsClosed(),
           endpoint.IsClosed() ? "closed" : "still open");
}

} // namespace

TEST_SUITE("command-layer") {
TEST_CASE("operations through the endpoint drive the back-end") {
    Async::Runtime runtime;
    Ops::OpRegistry registry;
    Ops::RegisterBuiltinOps(registry);
    Script::Control script{registry};
    CheckList checks;
    RunCommandLayerChecks(runtime, registry, script, checks);
    Verify(checks);
}
}
} // namespace Clavix::Tests

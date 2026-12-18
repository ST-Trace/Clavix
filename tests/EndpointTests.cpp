#include "Support.hpp"

#include <doctest.h>

#include "clavix/ops/Registry.hpp"
#include "clavix/protocol/StreamEndpoint.hpp"
#include "clavix/script/Control.hpp"
#include "clavix/server/Server.hpp"

#include <asio/experimental/awaitable_operators.hpp>

#include <format>
#include <string>
#include <utility>

namespace Clavix::Tests {

namespace {

void RunStreamEndpointChecks(Async::Runtime& runtime, Ops::OpRegistry& registry,
                             Script::Control& script, CheckList& checks) {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    using TcpEndpoint = Protocol::StreamEndpoint<asio::ip::tcp::socket>;

    const auto executor = runtime.Context().get_executor();
    asio::ip::tcp::socket clientSocket{executor};
    asio::ip::tcp::socket serverSocket{executor};
    try {
        using asio::experimental::awaitable_operators::operator&&;
        const auto address = asio::ip::make_address("127.0.0.1");
        asio::ip::tcp::acceptor acceptor{executor};
        acceptor.open(asio::ip::tcp::v4());
        acceptor.set_option(asio::socket_base::reuse_address{true});
        acceptor.bind({address, 0});
        acceptor.listen();
        const auto port = acceptor.local_endpoint().port();
        runtime.AwaitSync(([&]() -> asio::awaitable<void> {
            co_await (acceptor.async_accept(serverSocket, asio::use_awaitable) &&
                      clientSocket.async_connect({address, port}, asio::use_awaitable));
        })());
    } catch (const std::exception& error) {
        expect("endpoint: stream loopback connects", false, error.what());
        return;
    }

    TcpEndpoint serverEndpoint{std::move(serverSocket), Protocol::EndpointRole::Server};
    TcpEndpoint clientEndpoint{std::move(clientSocket), Protocol::EndpointRole::Client};

    Core::Session session{runtime, {}};
    Server::Server backend{runtime, serverEndpoint, session, registry, script};
    backend.Start();

    const auto handshakeOk = WaitUntil(runtime, [&] {
        return clientEndpoint.Epoch() != 0 && clientEndpoint.Epoch() == serverEndpoint.Epoch();
    });
    expect("endpoint: handshake over a stream shares the back-end epoch",
           handshakeOk && clientEndpoint.Epoch() != 0,
           std::format("client={} server={}", clientEndpoint.Epoch(), serverEndpoint.Epoch()));

    clientEndpoint.Send(Protocol::Operation::MakeResize(12, 40, 24));

    ScreenMirror mirror;
    std::uint32_t seen = 0;
    const auto first = runtime.AwaitSync(WaitForFrame(clientEndpoint, 1));
    bool sized = false;
    if (first) {
        seen = first->sequence;
        mirror.Apply(*first);
        sized = first->full && mirror.columns == 40 && mirror.rows == 12 &&
                first->epoch == serverEndpoint.Epoch();
    }
    expect("endpoint: stream server answers Resize with a full frame at its epoch", sized,
           std::format("seen={} size={}x{}", seen, mirror.columns, mirror.rows));

    auto pumpUntil = [&](const std::function<bool()>& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            auto frame = runtime.AwaitSync(WaitForFrame(clientEndpoint, seen + 1U));
            if (!frame) {
                return done();
            }
            seen = frame->sequence;
            mirror.Apply(*frame);
        } while (!done() && std::chrono::steady_clock::now() < deadline);
        return done();
    };

    clientEndpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"i"}));
    clientEndpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"h"}));
    clientEndpoint.Send(Protocol::Operation::MakeInput(
        Core::InputEvent{.kind = Core::Key::Character, .text = U"i"}));
    const auto typed =
        pumpUntil([&] { return session.Text() == "hi" && mirror.Line(0) == "1 hi"; });
    expect("endpoint: operations cross the stream and frames come back",
           typed && session.Text() == "hi" && mirror.Line(0) == "1 hi",
           std::format("text='{}' line='{}'", session.Text(), mirror.Line(0)));

    clientEndpoint.Send(Protocol::Operation::MakeSimple(Protocol::OperationKind::Quit));
    const auto closed = WaitUntil(runtime, [&] {
        return clientEndpoint.IsClosed() && serverEndpoint.IsClosed();
    });
    expect("endpoint: closing the stream back-end closes the front-end", closed,
           std::format("clientClosed={} serverClosed={}", clientEndpoint.IsClosed(),
                       serverEndpoint.IsClosed()));

    // Let the back-end's receive loop observe the closed channel before the
    // objects above are destroyed.
    WaitUntil(runtime, [] { return false; }, std::chrono::milliseconds(20));
}

} // namespace

TEST_SUITE("endpoint") {
TEST_CASE("stream endpoint handshake, round-trip and close over loopback TCP") {
    Async::Runtime runtime;
    Ops::OpRegistry registry;
    Ops::RegisterBuiltinOps(registry);
    Script::Control script{registry};
    CheckList checks;
    RunStreamEndpointChecks(runtime, registry, script, checks);
    Verify(checks);
}
}
} // namespace Clavix::Tests

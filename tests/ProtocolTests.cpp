#include "Support.hpp"

#include <doctest.h>

#include "clavix/protocol/Codec.hpp"
#include "clavix/protocol/Framing.hpp"
#include "clavix/protocol/Message.hpp"
#include "clavix/surface/Canvas.hpp"

#include <asio/experimental/awaitable_operators.hpp>

#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <print>
#include <span>
#include <stdexcept>
#include <string>

namespace Clavix::Tests {

namespace {

// Protocol v1: codec, handshake and framing. No transport is wired yet; the
// stream check uses a loopback socket purely as an asio byte stream.
auto RunProtocolChecks(CheckList& checks) -> asio::awaitable<void> {
    auto expect = [&checks](std::string_view label, bool passed, const std::string& actual) {
        Expect(checks, label, passed, actual);
    };

    auto Hex = [](std::span<const std::byte> bytes) {
        std::string text;
        for (const auto byte : bytes) {
            text += std::format("{:02X}", std::to_integer<unsigned>(byte));
        }
        return text;
    };

    // --- header layout ------------------------------------------------------
    const auto headerBytes = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ClientToServer,
        .flags = 0,
        .type = Protocol::TypeOf(Protocol::MessageType::Execute),
        .length = 0x1122334455667788ULL,
    });
    const auto headerText = Hex(headerBytes);
    const auto serverMagic = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ServerToClient,
    });
    expect("protocol: header is 16 little-endian bytes of CC/CS magic, flags, type and length",
           headerText == "43430000000102008877665544332211" && serverMagic[0] == std::byte{'C'} &&
               serverMagic[1] == std::byte{'S'},
           headerText);

    // --- operation round-trips ---------------------------------------------
    const std::array<Protocol::Operation, 9> operations{
        Protocol::Operation::MakeInput(
            Core::InputEvent{.kind = Core::Key::Character, .text = U"héllo 世界"}),
        Protocol::Operation::MakeInput(Core::InputEvent{.kind = Core::Key::Escape}),
        Protocol::Operation::MakeInput(Core::InputEvent{.kind = Core::Key::Redo}),
        Protocol::Operation::MakeResize(24, 80, 24),
        Protocol::Operation::MakeExecute("editor.replace_all", {"alpha", "beta"}),
        Protocol::Operation::MakeSimple(Protocol::OperationKind::Undo),
        Protocol::Operation::MakeSimple(Protocol::OperationKind::Redo),
        Protocol::Operation::MakeSimple(Protocol::OperationKind::RequestFull),
        Protocol::Operation::MakeSimple(Protocol::OperationKind::Quit),
    };

    bool operationsOk = true;
    std::string operationsDetail;
    for (const auto& operation : operations) {
        const auto encoded = Protocol::EncodeOperation(operation);
        if (!encoded) {
            operationsOk = false;
            operationsDetail = encoded.error().detail;
            break;
        }
        const auto decoded = Protocol::DecodeOperation(*encoded);
        if (!decoded) {
            operationsOk = false;
            operationsDetail = decoded.error().detail;
            break;
        }
        const auto again = Protocol::EncodeOperation(*decoded);
        if (!again || again->type != encoded->type || again->payload != encoded->payload) {
            operationsOk = false;
            operationsDetail = "re-encode differs";
            break;
        }
    }
    expect("protocol: every operation kind round-trips byte-idempotently", operationsOk,
           operationsDetail);

    bool textOk = false;
    if (const auto encoded = Protocol::EncodeOperation(operations.front())) {
        if (const auto decoded = Protocol::DecodeOperation(*encoded)) {
            textOk = decoded->kind == Protocol::OperationKind::Input &&
                     decoded->input.kind == Core::Key::Character &&
                     decoded->input.text == U"héllo 世界";
        }
    }
    expect("protocol: character input carries UTF-8 text intact", textOk, "char round-trip");

    // --- frames -------------------------------------------------------------
    using Surface::Cell;
    using Surface::Color;
    using Surface::Point;
    using Surface::Size;
    using Surface::Style;
    using Surface::TextAttribute;

    const auto styled = Style::Default()
                            .WithForeground(Color::Rgb(255, 128, 0))
                            .WithBackground(Color::Rgb(10, 20, 30))
                            .WithAttribute(TextAttribute::Bold)
                            .WithAttribute(TextAttribute::Underline);

    Protocol::Frame full;
    full.size = Size{.columns = 80, .rows = 24};
    full.cursor = Point{.column = 5, .row = 2};
    full.cursorVisible = true;
    full.sequence = 7;
    full.epoch = 0x1122334455667788ULL;
    full.full = true;
    full.rows.reserve(24);
    for (std::size_t row = 0; row < 24; ++row) {
        Protocol::FrameRow frameRow;
        frameRow.row = static_cast<std::uint16_t>(row);
        frameRow.column = 0;
        frameRow.cells.reserve(80);
        for (std::size_t column = 0; column < 80; ++column) {
            frameRow.cells.push_back(
                Cell{.text = " ", .width = 1, .style = Style::Default()});
        }
        full.rows.push_back(std::move(frameRow));
    }
    full.rows[0].cells[0] = Cell{.text = "世", .width = 2, .style = styled};

    bool fullOk = false;
    std::string fullDetail;
    if (const auto encoded = Protocol::EncodeFrame(full)) {
        if (encoded->type == Protocol::TypeOf(Protocol::MessageType::FullFrame)) {
            if (const auto decoded = Protocol::DecodeFrame(*encoded)) {
                const auto again = Protocol::EncodeFrame(*decoded);
                const auto& cell = decoded->rows[0].cells[0];
                const bool fields = decoded->size == full.size && decoded->cursor == full.cursor &&
                                    decoded->cursorVisible == full.cursorVisible &&
                                    decoded->sequence == full.sequence &&
                                    decoded->epoch == full.epoch && decoded->full &&
                                    decoded->rows.size() == full.rows.size();
                const bool cellOk =
                    cell.text == "世" && cell.width == 2 && cell.style == styled;
                fullOk = fields && cellOk && again && again->type == encoded->type &&
                         again->payload == encoded->payload;
                if (!fullOk) {
                    fullDetail = std::format("fields={} cell={}", fields, cellOk);
                }
            } else {
                fullDetail = decoded.error().detail;
            }
        } else {
            fullDetail = std::format("wrong frame type {:#010x}", encoded->type);
        }
    } else {
        fullDetail = encoded.error().detail;
    }
    expect("protocol: a full frame round-trips size, cursor, epoch, rows and styled cells",
           fullOk, fullDetail);

    Protocol::Frame damage;
    damage.cursor = Point{.column = 3, .row = 1};
    damage.cursorVisible = true;
    damage.sequence = 8;
    damage.epoch = full.epoch;
    damage.full = false;
    damage.rows.push_back(Protocol::FrameRow{
        .row = 1,
        .column = 2,
        .cells = {Cell{.text = "x", .width = 1, .style = Style::Default()}},
    });

    Protocol::Frame cursor;
    cursor.cursor = Point{.column = 9, .row = 4};
    cursor.cursorVisible = false;
    cursor.sequence = 9;
    cursor.epoch = full.epoch;
    cursor.full = false;

    bool damageOk = false;
    bool cursorOk = false;
    std::string frameDetail;
    if (const auto encoded = Protocol::EncodeFrame(damage)) {
        if (const auto decoded = Protocol::DecodeFrame(*encoded)) {
            const auto again = Protocol::EncodeFrame(*decoded);
            damageOk = encoded->type == Protocol::TypeOf(Protocol::MessageType::DamageFrame) &&
                       !decoded->full && decoded->rows.size() == 1 &&
                       decoded->rows[0].cells.size() == 1 &&
                       decoded->rows[0].cells[0].text == "x" &&
                       decoded->cursor == damage.cursor && decoded->sequence == damage.sequence &&
                       again && again->payload == encoded->payload;
            if (!damageOk) {
                frameDetail = "damage mismatch";
            }
        } else {
            frameDetail = decoded.error().detail;
        }
    } else {
        frameDetail = encoded.error().detail;
    }
    expect("protocol: a damage frame round-trips its rows without a size", damageOk, frameDetail);

    if (const auto encoded = Protocol::EncodeFrame(cursor)) {
        if (const auto decoded = Protocol::DecodeFrame(*encoded)) {
            const auto again = Protocol::EncodeFrame(*decoded);
            cursorOk = encoded->type == Protocol::TypeOf(Protocol::MessageType::CursorFrame) &&
                       !decoded->full && decoded->rows.empty() &&
                       decoded->cursor == cursor.cursor &&
                       decoded->cursorVisible == cursor.cursorVisible &&
                       decoded->sequence == cursor.sequence && again &&
                       again->payload == encoded->payload;
        }
    }
    expect("protocol: a cursor-only frame round-trips without rows", cursorOk, "cursor mismatch");

    const auto fullWire = Protocol::EncodeFrame(full);
    const auto damageWire = Protocol::EncodeFrame(damage);
    const auto cursorWire = Protocol::EncodeFrame(cursor);
    const auto wireSize = [](const auto& message) -> std::size_t {
        return message ? message->payload.size() + Protocol::kHeaderBytes : 0;
    };
    std::println(
        "protocol: measured frame sizes: full 80x24 = {} B ({} payload + 16), damage 1 row = {} B, "
        "cursor = {} B",
        wireSize(fullWire), fullWire ? fullWire->payload.size() : 0, wireSize(damageWire),
        wireSize(cursorWire));

    // --- malformed payloads -------------------------------------------------
    const auto truncated = Protocol::DecodeOperation(Protocol::Message{
        .type = Protocol::TypeOf(Protocol::MessageType::Char),
        .payload = std::string{"\x91", 1},
    });
    const auto noisyKey = Protocol::DecodeOperation(Protocol::Message{
        .type = Protocol::TypeOf(Protocol::MessageType::Escape),
        .payload = "x",
    });
    const auto shortWelcome = Protocol::DecodeWelcome(Protocol::Message{
        .type = Protocol::TypeOf(Protocol::MessageType::Welcome),
        .payload = std::string(8, '\0'),
    });
    expect("protocol: truncated msgpack, non-empty key payload and short handshake are rejected",
           !truncated &&
               truncated.error().kind == Protocol::CodecErrorKind::MalformedPayload &&
               !truncated.error().detail.empty() && !noisyKey &&
               noisyKey.error().kind == Protocol::CodecErrorKind::MalformedPayload &&
               !shortWelcome &&
               shortWelcome.error().kind == Protocol::CodecErrorKind::MalformedPayload,
           truncated ? "truncated decoded" : truncated.error().detail);

    // --- handshake ----------------------------------------------------------
    const auto accepted = Protocol::Negotiate(Protocol::Hello{.minVersion = 1, .maxVersion = 1});
    const auto refused = Protocol::Negotiate(Protocol::Hello{.minVersion = 2, .maxVersion = 3});
    const auto refusedWire = Protocol::DecodeRefuse(Protocol::EncodeRefuse(refused.refuse));
    expect("protocol: handshake negotiates v1 and reports server bounds when refusing",
           accepted.accepted && accepted.version == 1 && !refused.accepted &&
               refused.refuse.serverMin == 1 && refused.refuse.serverMax == 1 && refusedWire &&
               refusedWire->serverMin == 1 && refusedWire->serverMax == 1,
           std::format("accepted={} version={} refuse={}-{}", accepted.accepted, accepted.version,
                       refused.refuse.serverMin, refused.refuse.serverMax));

    const auto helloWire =
        Protocol::EncodeHello(Protocol::Hello{.minVersion = 1, .maxVersion = 2});
    const auto helloBack = Protocol::DecodeHello(helloWire);
    const auto welcomeWire = Protocol::EncodeWelcome(
        Protocol::Welcome{.version = 1, .epoch = 0x0123456789ABCDEFULL});
    const auto welcomeBack = Protocol::DecodeWelcome(welcomeWire);
    const auto wrongHello = Protocol::DecodeHello(welcomeWire);
    expect("protocol: Hello and Welcome are fixed 8/12 byte payloads that decode back",
           helloWire.payload.size() == 8 && helloBack && helloBack->minVersion == 1 &&
               helloBack->maxVersion == 2 && welcomeWire.payload.size() == 12 && welcomeBack &&
               welcomeBack->version == 1 && welcomeBack->epoch == 0x0123456789ABCDEFULL &&
               !wrongHello && wrongHello.error().kind == Protocol::CodecErrorKind::WrongType,
           std::format("hello={} welcome={} epoch={:#x}", helloWire.payload.size(),
                       welcomeWire.payload.size(), welcomeBack ? welcomeBack->epoch : 0));

    // --- unknown types ------------------------------------------------------
    using Protocol::UnknownAction;
    using Protocol::UnknownTypeAction;
    const auto unknownInput = Protocol::DecodeOperation(Protocol::Message{.type = 0x0001'0100U});
    const auto wrongDecoder =
        Protocol::DecodeOperation(Protocol::Message{.type = Protocol::TypeOf(Protocol::MessageType::FullFrame)});
    expect("protocol: unknown types follow the disconnect/ignore policy",
           UnknownAction(0x0000'0099U) == UnknownTypeAction::Disconnect &&
               UnknownAction(0x0003'0003U) == UnknownTypeAction::Disconnect &&
               UnknownAction(0x0001'0099U) == UnknownTypeAction::Ignore &&
               UnknownAction(0x0002'0099U) == UnknownTypeAction::Ignore &&
               UnknownAction(0x0003'0100U) == UnknownTypeAction::Ignore &&
               UnknownAction(0x0004'0001U) == UnknownTypeAction::Ignore &&
               UnknownAction(0x0005'0000U) == UnknownTypeAction::Ignore &&
               UnknownAction(0x0010'0000U) == UnknownTypeAction::Ignore && !unknownInput &&
               unknownInput.error().kind == Protocol::CodecErrorKind::UnknownType &&
               !wrongDecoder && wrongDecoder.error().kind == Protocol::CodecErrorKind::WrongType,
           unknownInput ? "unknown decoded" : unknownInput.error().detail);

    // --- header validation --------------------------------------------------
    const auto validHeader = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ClientToServer,
        .type = Protocol::TypeOf(Protocol::MessageType::Execute),
        .length = 12,
    });
    const auto validParsed = Protocol::ParseHeader(validHeader, Protocol::Direction::ClientToServer);
    const auto badMagic = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ServerToClient,
        .type = Protocol::TypeOf(Protocol::MessageType::Execute),
    });
    const auto badFlags = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ClientToServer,
        .flags = 1,
        .type = Protocol::TypeOf(Protocol::MessageType::Execute),
    });
    const auto tooLong = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ClientToServer,
        .type = Protocol::TypeOf(Protocol::MessageType::Execute),
        .length = Protocol::kMaxPayloadBytes + 1,
    });
    const auto wrongDirection = Protocol::EncodeHeader(Protocol::Header{
        .direction = Protocol::Direction::ClientToServer,
        .type = Protocol::TypeOf(Protocol::MessageType::FullFrame),
    });
    const auto badMagicParsed = Protocol::ParseHeader(badMagic, Protocol::Direction::ClientToServer);
    const auto badFlagsParsed = Protocol::ParseHeader(badFlags, Protocol::Direction::ClientToServer);
    const auto tooLongParsed = Protocol::ParseHeader(tooLong, Protocol::Direction::ClientToServer);
    const auto wrongDirectionParsed =
        Protocol::ParseHeader(wrongDirection, Protocol::Direction::ClientToServer);
    const auto errorKind = [](const auto& result) {
        return result ? std::string{"accepted"}
                      : std::format("{}", static_cast<int>(result.error().kind));
    };
    expect("protocol: bad magic, non-zero flags, oversized length and wrong direction are rejected",
           validParsed && validParsed->type == Protocol::TypeOf(Protocol::MessageType::Execute) &&
               validParsed->length == 12 && !badMagicParsed &&
               badMagicParsed.error().kind == Protocol::FramingErrorKind::BadMagic &&
               !badFlagsParsed &&
               badFlagsParsed.error().kind == Protocol::FramingErrorKind::BadFlags &&
               !tooLongParsed &&
               tooLongParsed.error().kind == Protocol::FramingErrorKind::LengthTooLarge &&
               !wrongDirectionParsed &&
               wrongDirectionParsed.error().kind == Protocol::FramingErrorKind::WrongDirection,
           std::format("magic={} flags={} length={} direction={}", errorKind(badMagicParsed),
                       errorKind(badFlagsParsed), errorKind(tooLongParsed),
                       errorKind(wrongDirectionParsed)));

    // --- async framing over a real asio stream (loopback socket) ------------
    bool streamOk = false;
    bool streamRejected = false;
    std::string streamDetail;
    try {
        const auto executor = co_await asio::this_coro::executor;
        const auto address = asio::ip::make_address("127.0.0.1");
        asio::ip::tcp::acceptor acceptor{executor};
        acceptor.open(asio::ip::tcp::v4());
        acceptor.set_option(asio::socket_base::reuse_address{true});
        acceptor.bind({address, 0});
        acceptor.listen();
        const auto port = acceptor.local_endpoint().port();

        asio::ip::tcp::socket client{executor};
        asio::ip::tcp::socket server{executor};
        using asio::experimental::awaitable_operators::operator&&;
        co_await (acceptor.async_accept(server, asio::use_awaitable) &&
                  client.async_connect({address, port}, asio::use_awaitable));

        if (const auto encoded = Protocol::EncodeOperation(operations[4]); encoded) {
            const auto written = co_await Protocol::WriteMessage(
                client, Protocol::Direction::ClientToServer, *encoded);
            if (!written) {
                streamDetail = written.error().detail;
            } else {
                const auto received = co_await Protocol::ReadMessage(
                    server, Protocol::Direction::ClientToServer);
                if (!received) {
                    streamDetail = received.error().detail;
                } else if (const auto decoded = Protocol::DecodeOperation(*received); !decoded) {
                    streamDetail = decoded.error().detail;
                } else {
                    const auto again = Protocol::EncodeOperation(*decoded);
                    streamOk = decoded->kind == Protocol::OperationKind::Execute &&
                               decoded->name == "editor.replace_all" &&
                               decoded->args.size() == 2 && decoded->args[0] == "alpha" &&
                               decoded->args[1] == "beta" && again &&
                               again->type == encoded->type &&
                               again->payload == encoded->payload;
                    if (!streamOk) {
                        streamDetail = "decoded mismatch";
                    }
                }
            }

            const auto badHeader = Protocol::EncodeHeader(Protocol::Header{
                .direction = Protocol::Direction::ClientToServer,
                .flags = 7,
                .type = Protocol::TypeOf(Protocol::MessageType::Quit),
            });
            co_await asio::async_write(client, asio::buffer(badHeader), asio::use_awaitable);
            const auto rejected = co_await Protocol::ReadMessage(
                server, Protocol::Direction::ClientToServer);
            streamRejected = !rejected &&
                             rejected.error().kind == Protocol::FramingErrorKind::BadFlags;
        } else {
            streamDetail = encoded.error().detail;
        }
    } catch (const std::exception& error) {
        streamDetail = error.what();
    }
    expect("protocol: WriteMessage and ReadMessage round-trip an operation over an asio stream",
           streamOk, streamDetail);
    expect("protocol: ReadMessage rejects a bad header on the stream before reading a payload",
           streamRejected, "bad header accepted");

    co_return;
}

} // namespace

TEST_SUITE("protocol") {
TEST_CASE("codec, handshake and framing round-trip") {
    Async::Runtime runtime;
    CheckList checks;
    runtime.AwaitSync(RunProtocolChecks(checks));
    Verify(checks);
}
}
} // namespace Clavix::Tests

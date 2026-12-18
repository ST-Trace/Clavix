#include "clavix/protocol/Codec.hpp"

#include "clavix/text/Utf8.hpp"

#include <glaze/msgpack.hpp>

#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Clavix::Protocol {

namespace {

struct KeyBinding {
    Core::Key key;
    MessageType type;
};

constexpr std::array<KeyBinding, 19> kKeyBindings{{
    {Core::Key::Escape, MessageType::Escape},
    {Core::Key::Enter, MessageType::Enter},
    {Core::Key::Tab, MessageType::Tab},
    {Core::Key::Backspace, MessageType::Backspace},
    {Core::Key::Delete, MessageType::Delete},
    {Core::Key::ArrowUp, MessageType::ArrowUp},
    {Core::Key::ArrowDown, MessageType::ArrowDown},
    {Core::Key::ArrowLeft, MessageType::ArrowLeft},
    {Core::Key::ArrowRight, MessageType::ArrowRight},
    {Core::Key::Home, MessageType::Home},
    {Core::Key::End, MessageType::End},
    {Core::Key::PageUp, MessageType::PageUp},
    {Core::Key::PageDown, MessageType::PageDown},
    {Core::Key::Save, MessageType::SaveKey},
    {Core::Key::Quit, MessageType::QuitKey},
    {Core::Key::Copy, MessageType::CopyKey},
    {Core::Key::Paste, MessageType::PasteKey},
    {Core::Key::Undo, MessageType::UndoKey},
    {Core::Key::Redo, MessageType::RedoKey},
}};

[[nodiscard]] auto KeyMessageType(Core::Key key) -> std::optional<MessageType> {
    for (const auto& binding : kKeyBindings) {
        if (binding.key == key) {
            return binding.type;
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto KeyFromMessageType(std::uint32_t type) -> std::optional<Core::Key> {
    for (const auto& binding : kKeyBindings) {
        if (TypeOf(binding.type) == type) {
            return binding.key;
        }
    }
    return std::nullopt;
}

/// Whether `type` is defined by the v1 catalogue (used to tell UnknownType apart
/// from a defined message handed to the wrong decoder).
[[nodiscard]] constexpr auto IsDefinedMessage(std::uint32_t type) -> bool {
    if (type == TypeOf(MessageType::Hello) || type == TypeOf(MessageType::Welcome) ||
        type == TypeOf(MessageType::Refuse)) {
        return true;
    }
    const auto typeClass = TypeClass(type);
    const auto group = TypeGroup(type);
    const auto id = static_cast<std::uint8_t>(type & 0xFFU);
    if (typeClass == 0x0001U) {
        return group == 0x00U && id <= 0x13U;
    }
    if (typeClass == 0x0002U) {
        return (group == 0x00U && id <= 0x02U) || (group == 0x01U && id <= 0x02U);
    }
    if (typeClass == 0x0003U) {
        return group == 0x00U && id <= 0x02U;
    }
    return false;
}

[[nodiscard]] auto EncodeUtf8(std::u32string_view text) -> std::string {
    std::string out;
    out.reserve(text.size());
    for (const auto codepoint : text) {
        Text::AppendUtf8(out, codepoint);
    }
    return out;
}

void AppendLe(std::string& out, std::uint64_t value, std::size_t byteCount) {
    for (std::size_t index = 0; index < byteCount; ++index) {
        out.push_back(static_cast<char>((value >> (index * 8U)) & 0xFFU));
    }
}

[[nodiscard]] auto ReadLe(std::string_view bytes, std::size_t offset, std::size_t byteCount)
    -> std::uint64_t {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < byteCount; ++index) {
        const auto byte = static_cast<unsigned char>(bytes[offset + index]);
        value |= static_cast<std::uint64_t>(byte) << (index * 8U);
    }
    return value;
}

template <typename T>
[[nodiscard]] auto EncodePayload(const T& value, MessageType type)
    -> std::expected<std::string, CodecError> {
    std::string bytes{};
    const auto status = glz::write_msgpack(value, bytes);
    if (status) {
        return std::unexpected(CodecError{
            CodecErrorKind::InvalidOperation,
            std::format("type {:#010x}: {}", TypeOf(type), glz::format_error(status)),
        });
    }
    return bytes;
}

template <typename T>
[[nodiscard]] auto DecodePayload(const Message& message) -> std::expected<T, CodecError> {
    T value{};
    const auto status = glz::read_msgpack(value, std::string_view{message.payload});
    if (status) {
        return std::unexpected(CodecError{
            CodecErrorKind::MalformedPayload,
            std::format("type {:#010x}: {}", message.type, glz::format_error(status)),
        });
    }
    return value;
}

[[nodiscard]] auto RejectNonEmptyPayload(const Message& message)
    -> std::optional<CodecError> {
    if (!message.payload.empty()) {
        return CodecError{
            CodecErrorKind::MalformedPayload,
            std::format("type {:#010x} takes no payload, got {} byte(s)", message.type,
                        message.payload.size()),
        };
    }
    return std::nullopt;
}

[[nodiscard]] auto HandshakePayload(const Message& message, MessageType expected,
                                    std::size_t byteCount)
    -> std::expected<std::string_view, CodecError> {
    if (message.type != TypeOf(expected)) {
        return std::unexpected(CodecError{
            CodecErrorKind::WrongType,
            std::format("expected handshake type {:#010x}, got {:#010x}", TypeOf(expected),
                        message.type),
        });
    }
    if (message.payload.size() != byteCount) {
        return std::unexpected(CodecError{
            CodecErrorKind::MalformedPayload,
            std::format("handshake type {:#010x} needs {} byte(s), got {}", message.type,
                        byteCount, message.payload.size()),
        });
    }
    return std::string_view{message.payload};
}

[[nodiscard]] auto MakeError(CodecErrorKind kind, std::string detail)
    -> std::unexpected<CodecError> {
    return std::unexpected(CodecError{.kind = kind, .detail = std::move(detail)});
}

} // namespace

auto EncodeOperation(const Operation& operation) -> std::expected<Message, CodecError> {
    switch (operation.kind) {
        case OperationKind::Input: {
            const auto& input = operation.input;
            if (input.kind == Core::Key::Character) {
                const CharPayload payload{.text = EncodeUtf8(input.text)};
                auto bytes = EncodePayload(payload, MessageType::Char);
                if (!bytes) {
                    return std::unexpected(std::move(bytes.error()));
                }
                return Message{.type = TypeOf(MessageType::Char), .payload = std::move(*bytes)};
            }
            if (input.kind == Core::Key::None) {
                return MakeError(CodecErrorKind::InvalidOperation,
                                 "input event has Core::Key::None");
            }
            const auto type = KeyMessageType(input.kind);
            if (!type) {
                return MakeError(CodecErrorKind::InvalidOperation,
                                 "input event has no wire message");
            }
            return Message{.type = TypeOf(*type)};
        }

        case OperationKind::Resize: {
            const ResizePayload payload{
                .rows = operation.rows,
                .columns = operation.columns,
                .colorDepth = operation.colorDepth,
            };
            auto bytes = EncodePayload(payload, MessageType::Resize);
            if (!bytes) {
                return std::unexpected(std::move(bytes.error()));
            }
            return Message{.type = TypeOf(MessageType::Resize), .payload = std::move(*bytes)};
        }

        case OperationKind::Execute: {
            const ExecutePayload payload{.name = operation.name, .args = operation.args};
            auto bytes = EncodePayload(payload, MessageType::Execute);
            if (!bytes) {
                return std::unexpected(std::move(bytes.error()));
            }
            return Message{.type = TypeOf(MessageType::Execute), .payload = std::move(*bytes)};
        }

        case OperationKind::Undo:
            return Message{.type = TypeOf(MessageType::Undo)};

        case OperationKind::Redo:
            return Message{.type = TypeOf(MessageType::Redo)};

        case OperationKind::RequestFull:
            return Message{.type = TypeOf(MessageType::RequestFull)};

        case OperationKind::Quit:
            return Message{.type = TypeOf(MessageType::Quit)};
    }

    return MakeError(CodecErrorKind::InvalidOperation, "unknown operation kind");
}

auto DecodeOperation(const Message& message) -> std::expected<Operation, CodecError> {
    const auto type = message.type;

    if (type == TypeOf(MessageType::Char)) {
        auto payload = DecodePayload<CharPayload>(message);
        if (!payload) {
            return std::unexpected(std::move(payload.error()));
        }
        Operation operation;
        operation.kind = OperationKind::Input;
        operation.input.kind = Core::Key::Character;
        operation.input.text = Text::DecodeUtf8(payload->text);
        return operation;
    }

    if (const auto key = KeyFromMessageType(type)) {
        if (const auto error = RejectNonEmptyPayload(message)) {
            return std::unexpected(std::move(*error));
        }
        return Operation{.kind = OperationKind::Input,
                         .input = Core::InputEvent{.kind = *key}};
    }

    if (type == TypeOf(MessageType::Resize)) {
        auto payload = DecodePayload<ResizePayload>(message);
        if (!payload) {
            return std::unexpected(std::move(payload.error()));
        }
        Operation operation;
        operation.kind = OperationKind::Resize;
        operation.rows = payload->rows;
        operation.columns = payload->columns;
        operation.colorDepth = payload->colorDepth;
        return operation;
    }

    if (type == TypeOf(MessageType::Execute)) {
        auto payload = DecodePayload<ExecutePayload>(message);
        if (!payload) {
            return std::unexpected(std::move(payload.error()));
        }
        Operation operation;
        operation.kind = OperationKind::Execute;
        operation.name = std::move(payload->name);
        operation.args = std::move(payload->args);
        return operation;
    }

    if (type == TypeOf(MessageType::Undo) || type == TypeOf(MessageType::Redo) ||
        type == TypeOf(MessageType::RequestFull) || type == TypeOf(MessageType::Quit)) {
        if (const auto error = RejectNonEmptyPayload(message)) {
            return std::unexpected(std::move(*error));
        }
        if (type == TypeOf(MessageType::Undo)) {
            return Operation{.kind = OperationKind::Undo};
        }
        if (type == TypeOf(MessageType::Redo)) {
            return Operation{.kind = OperationKind::Redo};
        }
        if (type == TypeOf(MessageType::RequestFull)) {
            return Operation{.kind = OperationKind::RequestFull};
        }
        return Operation{.kind = OperationKind::Quit};
    }

    if (IsDefinedMessage(type)) {
        return MakeError(CodecErrorKind::WrongType,
                         std::format("type {:#010x} is not a client->server operation", type));
    }
    return MakeError(CodecErrorKind::UnknownType, std::format("unknown message type {:#010x}", type));
}

auto EncodeFrame(const Frame& frame) -> std::expected<Message, CodecError> {
    if (frame.size.columns > 0xFFFFU || frame.size.rows > 0xFFFFU ||
        frame.cursor.column > 0xFFFFU || frame.cursor.row > 0xFFFFU) {
        return MakeError(CodecErrorKind::InvalidOperation, "frame geometry does not fit u16");
    }

    const auto cursorColumn = static_cast<std::uint16_t>(frame.cursor.column);
    const auto cursorRow = static_cast<std::uint16_t>(frame.cursor.row);

    if (frame.full) {
        const FullFramePayload payload{
            .columnCount = static_cast<std::uint16_t>(frame.size.columns),
            .rowCount = static_cast<std::uint16_t>(frame.size.rows),
            .cursorColumn = cursorColumn,
            .cursorRow = cursorRow,
            .cursorVisible = frame.cursorVisible,
            .epoch = frame.epoch,
            .sequence = frame.sequence,
            .rows = frame.rows,
        };
        auto bytes = EncodePayload(payload, MessageType::FullFrame);
        if (!bytes) {
            return std::unexpected(std::move(bytes.error()));
        }
        return Message{.type = TypeOf(MessageType::FullFrame), .payload = std::move(*bytes)};
    }

    if (frame.rows.empty()) {
        const CursorFramePayload payload{
            .cursorColumn = cursorColumn,
            .cursorRow = cursorRow,
            .cursorVisible = frame.cursorVisible,
            .epoch = frame.epoch,
            .sequence = frame.sequence,
        };
        auto bytes = EncodePayload(payload, MessageType::CursorFrame);
        if (!bytes) {
            return std::unexpected(std::move(bytes.error()));
        }
        return Message{.type = TypeOf(MessageType::CursorFrame), .payload = std::move(*bytes)};
    }

    const DamageFramePayload payload{
        .cursorColumn = cursorColumn,
        .cursorRow = cursorRow,
        .cursorVisible = frame.cursorVisible,
        .epoch = frame.epoch,
        .sequence = frame.sequence,
        .rows = frame.rows,
    };
    auto bytes = EncodePayload(payload, MessageType::DamageFrame);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    return Message{.type = TypeOf(MessageType::DamageFrame), .payload = std::move(*bytes)};
}

auto DecodeFrame(const Message& message) -> std::expected<Frame, CodecError> {
    const auto type = message.type;

    if (type == TypeOf(MessageType::FullFrame)) {
        auto payload = DecodePayload<FullFramePayload>(message);
        if (!payload) {
            return std::unexpected(std::move(payload.error()));
        }
        Frame frame;
        frame.size = Surface::Size{.columns = payload->columnCount, .rows = payload->rowCount};
        frame.cursor = Surface::Point{.column = payload->cursorColumn, .row = payload->cursorRow};
        frame.cursorVisible = payload->cursorVisible;
        frame.rows = std::move(payload->rows);
        frame.sequence = payload->sequence;
        frame.epoch = payload->epoch;
        frame.full = true;
        return frame;
    }

    if (type == TypeOf(MessageType::DamageFrame)) {
        auto payload = DecodePayload<DamageFramePayload>(message);
        if (!payload) {
            return std::unexpected(std::move(payload.error()));
        }
        Frame frame;
        frame.cursor = Surface::Point{.column = payload->cursorColumn, .row = payload->cursorRow};
        frame.cursorVisible = payload->cursorVisible;
        frame.rows = std::move(payload->rows);
        frame.sequence = payload->sequence;
        frame.epoch = payload->epoch;
        frame.full = false;
        return frame;
    }

    if (type == TypeOf(MessageType::CursorFrame)) {
        auto payload = DecodePayload<CursorFramePayload>(message);
        if (!payload) {
            return std::unexpected(std::move(payload.error()));
        }
        Frame frame;
        frame.cursor = Surface::Point{.column = payload->cursorColumn, .row = payload->cursorRow};
        frame.cursorVisible = payload->cursorVisible;
        frame.sequence = payload->sequence;
        frame.epoch = payload->epoch;
        frame.full = false;
        return frame;
    }

    if (IsDefinedMessage(type)) {
        return MakeError(CodecErrorKind::WrongType,
                         std::format("type {:#010x} is not a server->client frame", type));
    }
    return MakeError(CodecErrorKind::UnknownType, std::format("unknown message type {:#010x}", type));
}

auto EncodeHello(const Hello& hello) -> Message {
    std::string payload;
    payload.reserve(8);
    AppendLe(payload, hello.minVersion, 4);
    AppendLe(payload, hello.maxVersion, 4);
    return Message{.type = TypeOf(MessageType::Hello), .payload = std::move(payload)};
}

auto DecodeHello(const Message& message) -> std::expected<Hello, CodecError> {
    auto payload = HandshakePayload(message, MessageType::Hello, 8);
    if (!payload) {
        return std::unexpected(std::move(payload.error()));
    }
    return Hello{
        .minVersion = static_cast<std::uint32_t>(ReadLe(*payload, 0, 4)),
        .maxVersion = static_cast<std::uint32_t>(ReadLe(*payload, 4, 4)),
    };
}

auto EncodeWelcome(const Welcome& welcome) -> Message {
    std::string payload;
    payload.reserve(12);
    AppendLe(payload, welcome.version, 4);
    AppendLe(payload, welcome.epoch, 8);
    return Message{.type = TypeOf(MessageType::Welcome), .payload = std::move(payload)};
}

auto DecodeWelcome(const Message& message) -> std::expected<Welcome, CodecError> {
    auto payload = HandshakePayload(message, MessageType::Welcome, 12);
    if (!payload) {
        return std::unexpected(std::move(payload.error()));
    }
    return Welcome{
        .version = static_cast<std::uint32_t>(ReadLe(*payload, 0, 4)),
        .epoch = ReadLe(*payload, 4, 8),
    };
}

auto EncodeRefuse(const Refuse& refuse) -> Message {
    std::string payload;
    payload.reserve(8);
    AppendLe(payload, refuse.serverMin, 4);
    AppendLe(payload, refuse.serverMax, 4);
    return Message{.type = TypeOf(MessageType::Refuse), .payload = std::move(payload)};
}

auto DecodeRefuse(const Message& message) -> std::expected<Refuse, CodecError> {
    auto payload = HandshakePayload(message, MessageType::Refuse, 8);
    if (!payload) {
        return std::unexpected(std::move(payload.error()));
    }
    return Refuse{
        .serverMin = static_cast<std::uint32_t>(ReadLe(*payload, 0, 4)),
        .serverMax = static_cast<std::uint32_t>(ReadLe(*payload, 4, 4)),
    };
}

} // namespace Clavix::Protocol

#pragma once

#include "clavix/protocol/Frame.hpp"
#include "clavix/protocol/Message.hpp"
#include "clavix/protocol/Operation.hpp"
#include "clavix/surface/Canvas.hpp"

#include <glaze/core/common.hpp>

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace Clavix::Protocol {

enum class CodecErrorKind : std::uint8_t {
    /// The type is not defined in the negotiated version (see UnknownAction).
    UnknownType,
    /// The type exists but is not accepted by this decoder (for example a frame
    /// handed to the operation decoder).
    WrongType,
    /// The payload is not valid msgpack for its schema, or a handshake payload
    /// has the wrong size.
    MalformedPayload,
    /// The in-memory value has no wire representation (for example Key::None or
    /// a frame wider than 65535 cells).
    InvalidOperation,
};

struct CodecError {
    CodecErrorKind kind{CodecErrorKind::MalformedPayload};
    std::string detail{};
};

// --- payload schemas --------------------------------------------------------
//
// Every payload is a positional msgpack array: the field order in the struct is
// the schema, and the message type id already says which schema applies. Colors
// travel as [isDefault, red, green, blue]; styles as [foreground, background,
// attributes]; cells as [text, width, style]; frame rows as [row, column, cells].

struct CharPayload {
    std::string text{};
};

struct ResizePayload {
    std::uint16_t rows{0};
    std::uint16_t columns{0};
    std::uint8_t colorDepth{24};
};

struct ExecutePayload {
    std::string name{};
    std::vector<std::string> args{};
};

struct FullFramePayload {
    std::uint16_t columnCount{0};
    std::uint16_t rowCount{0};
    std::uint16_t cursorColumn{0};
    std::uint16_t cursorRow{0};
    bool cursorVisible{false};
    std::uint64_t epoch{1};
    std::uint32_t sequence{0};
    std::vector<FrameRow> rows{};
};

struct DamageFramePayload {
    std::uint16_t cursorColumn{0};
    std::uint16_t cursorRow{0};
    bool cursorVisible{false};
    std::uint64_t epoch{1};
    std::uint32_t sequence{0};
    std::vector<FrameRow> rows{};
};

struct CursorFramePayload {
    std::uint16_t cursorColumn{0};
    std::uint16_t cursorRow{0};
    bool cursorVisible{false};
    std::uint64_t epoch{1};
    std::uint32_t sequence{0};
};

/// Encode an in-memory Operation into its v1 wire message (type id + payload).
/// Character input is converted to UTF-8; key events carry an empty payload.
[[nodiscard]] auto EncodeOperation(const Operation& operation)
    -> std::expected<Message, CodecError>;

/// Decode a client-to-server message into an Operation. An unknown type returns
/// UnknownType; check UnknownAction() for whether to ignore or disconnect.
[[nodiscard]] auto DecodeOperation(const Message& message)
    -> std::expected<Operation, CodecError>;

/// Encode a Frame. `full` selects FullFrame; otherwise an empty `rows` selects
/// CursorFrame and a non-empty one selects DamageFrame.
[[nodiscard]] auto EncodeFrame(const Frame& frame) -> std::expected<Message, CodecError>;

/// Decode a server-to-client frame message. FullFrame carries the surface size;
/// DamageFrame and CursorFrame leave `size` zero because the wire omits it.
[[nodiscard]] auto DecodeFrame(const Message& message) -> std::expected<Frame, CodecError>;

// --- handshake: fixed-width little-endian payloads, not msgpack ---------------

[[nodiscard]] auto EncodeHello(const Hello& hello) -> Message;
[[nodiscard]] auto DecodeHello(const Message& message) -> std::expected<Hello, CodecError>;

[[nodiscard]] auto EncodeWelcome(const Welcome& welcome) -> Message;
[[nodiscard]] auto DecodeWelcome(const Message& message) -> std::expected<Welcome, CodecError>;

[[nodiscard]] auto EncodeRefuse(const Refuse& refuse) -> Message;
[[nodiscard]] auto DecodeRefuse(const Message& message) -> std::expected<Refuse, CodecError>;

} // namespace Clavix::Protocol

// Meta lives next to the protocol schema, never in a .cpp. The order of fields in
// each `glz::array` is the wire order and must match the design document.

template <>
struct glz::meta<Clavix::Surface::Color> {
    using T = Clavix::Surface::Color;
    static constexpr auto value = glz::array(&T::isDefault, &T::red, &T::green, &T::blue);
};

template <>
struct glz::meta<Clavix::Surface::Style> {
    using T = Clavix::Surface::Style;
    static constexpr auto value = glz::array(&T::foreground, &T::background, &T::attributes);
};

template <>
struct glz::meta<Clavix::Surface::Cell> {
    using T = Clavix::Surface::Cell;
    static constexpr auto value = glz::array(&T::text, &T::width, &T::style);
};

template <>
struct glz::meta<Clavix::Protocol::FrameRow> {
    using T = Clavix::Protocol::FrameRow;
    static constexpr auto value = glz::array(&T::row, &T::column, &T::cells);
};

template <>
struct glz::meta<Clavix::Protocol::CharPayload> {
    using T = Clavix::Protocol::CharPayload;
    static constexpr auto value = glz::array(&T::text);
};

template <>
struct glz::meta<Clavix::Protocol::ResizePayload> {
    using T = Clavix::Protocol::ResizePayload;
    static constexpr auto value = glz::array(&T::rows, &T::columns, &T::colorDepth);
};

template <>
struct glz::meta<Clavix::Protocol::ExecutePayload> {
    using T = Clavix::Protocol::ExecutePayload;
    static constexpr auto value = glz::array(&T::name, &T::args);
};

template <>
struct glz::meta<Clavix::Protocol::FullFramePayload> {
    using T = Clavix::Protocol::FullFramePayload;
    static constexpr auto value = glz::array(&T::columnCount, &T::rowCount, &T::cursorColumn,
                                             &T::cursorRow, &T::cursorVisible, &T::epoch,
                                             &T::sequence, &T::rows);
};

template <>
struct glz::meta<Clavix::Protocol::DamageFramePayload> {
    using T = Clavix::Protocol::DamageFramePayload;
    static constexpr auto value =
        glz::array(&T::cursorColumn, &T::cursorRow, &T::cursorVisible, &T::epoch, &T::sequence,
                   &T::rows);
};

template <>
struct glz::meta<Clavix::Protocol::CursorFramePayload> {
    using T = Clavix::Protocol::CursorFramePayload;
    static constexpr auto value = glz::array(&T::cursorColumn, &T::cursorRow, &T::cursorVisible,
                                             &T::epoch, &T::sequence);
};

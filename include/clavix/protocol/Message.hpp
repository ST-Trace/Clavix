#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace Clavix::Protocol {

/// Which way a message travels. The 2-byte magic in every frame header encodes it.
enum class Direction : std::uint8_t {
    ClientToServer,
    ServerToClient,
};

/// Protocol version v1. Negotiated once in the handshake, never carried per frame.
inline constexpr std::uint32_t kProtocolVersion = 1;

/// Hard cap on payload bytes; a longer frame closes the connection, never allocates.
inline constexpr std::uint64_t kMaxPayloadBytes = 4ULL * 1024ULL * 1024ULL;

/// Wire message identifier: u32 = [class:16 | group:8 | id:8].
enum class MessageType : std::uint32_t {
    // class 0x0000 -- control / handshake
    Hello = 0x0000'0001,
    Welcome = 0x0000'0002,
    Refuse = 0x0000'0003,

    // class 0x0001 -- input (client -> server)
    Char = 0x0001'0000,
    Escape = 0x0001'0001,
    Enter = 0x0001'0002,
    Tab = 0x0001'0003,
    Backspace = 0x0001'0004,
    Delete = 0x0001'0005,
    ArrowUp = 0x0001'0006,
    ArrowDown = 0x0001'0007,
    ArrowLeft = 0x0001'0008,
    ArrowRight = 0x0001'0009,
    Home = 0x0001'000A,
    End = 0x0001'000B,
    PageUp = 0x0001'000C,
    PageDown = 0x0001'000D,
    SaveKey = 0x0001'000E,
    QuitKey = 0x0001'000F,
    CopyKey = 0x0001'0010,
    PasteKey = 0x0001'0011,
    UndoKey = 0x0001'0012,
    RedoKey = 0x0001'0013,

    // class 0x0002 -- commands (client -> server)
    Resize = 0x0002'0000,
    RequestFull = 0x0002'0001,
    Quit = 0x0002'0002,
    Execute = 0x0002'0100,
    Undo = 0x0002'0101,
    Redo = 0x0002'0102,

    // class 0x0003 -- frames (server -> client)
    FullFrame = 0x0003'0000,
    DamageFrame = 0x0003'0001,
    CursorFrame = 0x0003'0002,
};

/// One untagged payload as read from or written to the wire. `type` stays a raw
/// u32 so an unknown identifier can be inspected before it is ignored or rejected.
struct Message {
    std::uint32_t type{0};
    std::string payload{};
};

[[nodiscard]] constexpr auto TypeOf(MessageType type) noexcept -> std::uint32_t {
    return static_cast<std::uint32_t>(type);
}

[[nodiscard]] constexpr auto TypeClass(std::uint32_t type) noexcept -> std::uint16_t {
    return static_cast<std::uint16_t>(type >> 16U);
}

[[nodiscard]] constexpr auto TypeGroup(std::uint32_t type) noexcept -> std::uint8_t {
    return static_cast<std::uint8_t>((type >> 8U) & 0xFFU);
}

/// Direction of a v1 message type; nullopt for unknown or bidirectional IDs.
[[nodiscard]] constexpr auto DirectionOf(std::uint32_t type) noexcept -> std::optional<Direction> {
    if (type == TypeOf(MessageType::Hello)) {
        return Direction::ClientToServer;
    }
    if (type == TypeOf(MessageType::Welcome) || type == TypeOf(MessageType::Refuse)) {
        return Direction::ServerToClient;
    }
    const auto typeClass = TypeClass(type);
    if (typeClass == 0x0001U || typeClass == 0x0002U) {
        return Direction::ClientToServer;
    }
    if (typeClass == 0x0003U || typeClass == 0x0004U) {
        return Direction::ServerToClient;
    }
    return std::nullopt;
}

/// What to do with an unknown type in a negotiated version (design doc section 4).
enum class UnknownTypeAction : std::uint8_t {
    Disconnect,
    Ignore,
};

/// Control and core-frame unknowns drop the connection; everything else is
/// ignored after logging so optional UI or newer optional messages stay safe.
[[nodiscard]] constexpr auto UnknownAction(std::uint32_t type) noexcept -> UnknownTypeAction {
    const auto typeClass = TypeClass(type);
    if (typeClass == 0x0000U) {
        return UnknownTypeAction::Disconnect;
    }
    if (typeClass == 0x0003U && TypeGroup(type) == 0x00U) {
        return UnknownTypeAction::Disconnect;
    }
    return UnknownTypeAction::Ignore;
}

// --- handshake payloads: fixed-width little-endian, frozen across versions ------

struct Hello {
    std::uint32_t minVersion{kProtocolVersion};
    std::uint32_t maxVersion{kProtocolVersion};
};

struct Welcome {
    std::uint32_t version{kProtocolVersion};
    std::uint64_t epoch{0};
};

struct Refuse {
    std::uint32_t serverMin{kProtocolVersion};
    std::uint32_t serverMax{kProtocolVersion};
};

struct HandshakeResult {
    bool accepted{false};
    std::uint32_t version{0};
    Refuse refuse{};
};

/// Intersect the client's [min, max] with the server's range. The highest common
/// version wins; on an empty intersection `refuse` tells the client what the
/// server does support.
[[nodiscard]] constexpr auto Negotiate(const Hello& hello,
                                       std::uint32_t serverMin = kProtocolVersion,
                                       std::uint32_t serverMax = kProtocolVersion) noexcept
    -> HandshakeResult {
    const auto low = hello.minVersion > serverMin ? hello.minVersion : serverMin;
    const auto high = hello.maxVersion < serverMax ? hello.maxVersion : serverMax;
    if (hello.minVersion <= hello.maxVersion && serverMin <= serverMax && low <= high) {
        return HandshakeResult{.accepted = true, .version = high};
    }
    return HandshakeResult{
        .accepted = false,
        .refuse = Refuse{.serverMin = serverMin, .serverMax = serverMax},
    };
}

} // namespace Clavix::Protocol

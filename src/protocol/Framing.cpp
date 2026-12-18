#include "clavix/protocol/Framing.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>

namespace Clavix::Protocol {

namespace {

[[nodiscard]] constexpr auto MagicBytes(Direction direction) -> std::array<std::byte, 2> {
    if (direction == Direction::ClientToServer) {
        return {std::byte{'C'}, std::byte{'C'}};
    }
    return {std::byte{'C'}, std::byte{'S'}};
}

[[nodiscard]] constexpr auto MagicName(Direction direction) -> std::string_view {
    if (direction == Direction::ClientToServer) {
        return "CC";
    }
    return "CS";
}

[[nodiscard]] constexpr auto DirectionName(Direction direction) -> std::string_view {
    if (direction == Direction::ClientToServer) {
        return "client->server";
    }
    return "server->client";
}

auto WriteLe(std::byte* out, std::uint64_t value, std::size_t byteCount) -> std::byte* {
    for (std::size_t index = 0; index < byteCount; ++index) {
        out[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
    }
    return out + byteCount;
}

[[nodiscard]] auto ReadLe(const std::byte* in, std::size_t byteCount) -> std::uint64_t {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < byteCount; ++index) {
        value |= static_cast<std::uint64_t>(std::to_integer<unsigned char>(in[index]))
                 << (index * 8U);
    }
    return value;
}

[[nodiscard]] auto AsChar(std::byte value) -> char {
    return static_cast<char>(std::to_integer<unsigned char>(value));
}

} // namespace

auto EncodeHeader(const Header& header) -> std::array<std::byte, kHeaderBytes> {
    std::array<std::byte, kHeaderBytes> bytes{};
    const auto magic = MagicBytes(header.direction);
    bytes[0] = magic[0];
    bytes[1] = magic[1];
    auto* cursor = bytes.data() + 2;
    cursor = WriteLe(cursor, header.flags, 2);
    cursor = WriteLe(cursor, header.type, 4);
    (void)WriteLe(cursor, header.length, 8);
    return bytes;
}

auto ParseHeader(std::span<const std::byte, kHeaderBytes> bytes, Direction expected)
    -> std::expected<Header, FramingError> {
    const auto want = MagicBytes(expected);
    const auto gotFirst = bytes[0];
    const auto gotSecond = bytes[1];
    if (gotFirst != want[0] || gotSecond != want[1]) {
        return std::unexpected(FramingError{
            FramingErrorKind::BadMagic,
            std::format("expected magic {} for {}, got '{}{}'", MagicName(expected),
                        DirectionName(expected), AsChar(gotFirst), AsChar(gotSecond)),
        });
    }

    const auto flags = static_cast<std::uint16_t>(ReadLe(bytes.data() + 2, 2));
    if (flags != 0) {
        return std::unexpected(FramingError{
            FramingErrorKind::BadFlags,
            std::format("v1 requires flags=0, got {:#06x}", flags),
        });
    }

    const auto type = static_cast<std::uint32_t>(ReadLe(bytes.data() + 4, 4));
    const auto length = ReadLe(bytes.data() + 8, 8);
    if (length > kMaxPayloadBytes) {
        return std::unexpected(FramingError{
            FramingErrorKind::LengthTooLarge,
            std::format("payload length {} exceeds the {} byte cap", length, kMaxPayloadBytes),
        });
    }

    if (const auto known = DirectionOf(type); known && *known != expected) {
        return std::unexpected(FramingError{
            FramingErrorKind::WrongDirection,
            std::format("type {:#010x} travels {}, not {}", type, DirectionName(*known),
                        DirectionName(expected)),
        });
    }

    return Header{
        .direction = expected,
        .flags = flags,
        .type = type,
        .length = length,
    };
}

} // namespace Clavix::Protocol

#pragma once

#include "clavix/protocol/Message.hpp"

#include <asio.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace Clavix::Protocol {

/// Fixed size of every frame header: magic | flags | type | length.
inline constexpr std::size_t kHeaderBytes = 16;

enum class FramingErrorKind : std::uint8_t {
    /// The direction magic is not the one this side accepts.
    BadMagic,
    /// v1 requires flags to be zero.
    BadFlags,
    /// Declared payload length is above kMaxPayloadBytes.
    LengthTooLarge,
    /// A known message type travelled the wrong direction.
    WrongDirection,
    /// The byte stream failed or ended before a complete message arrived.
    Stream,
};

struct FramingError {
    FramingErrorKind kind{FramingErrorKind::Stream};
    std::string detail{};
};

/// One decoded 16-byte frame header.
struct Header {
    Direction direction{Direction::ClientToServer};
    std::uint16_t flags{0};
    std::uint32_t type{0};
    std::uint64_t length{0};
};

/// Serialise a header (16 bytes, little-endian) into bytes.
[[nodiscard]] auto EncodeHeader(const Header& header) -> std::array<std::byte, kHeaderBytes>;

/// Validate and decode one 16-byte header. `expected` is the direction this side
/// accepts: the magic must match, flags must be zero, the length must stay at or
/// below kMaxPayloadBytes, and a type with a known direction must agree with it.
[[nodiscard]] auto ParseHeader(std::span<const std::byte, kHeaderBytes> bytes, Direction expected)
    -> std::expected<Header, FramingError>;

/// Read one complete message: the 16-byte header, then exactly `length` payload
/// bytes. A stream error, including EOF, becomes FramingErrorKind::Stream.
template <typename Stream>
[[nodiscard]] auto ReadMessage(Stream& stream, Direction expected)
    -> asio::awaitable<std::expected<Message, FramingError>> {
    std::array<std::byte, kHeaderBytes> headerBytes{};
    asio::error_code error{};
    co_await asio::async_read(stream, asio::buffer(headerBytes),
                              asio::redirect_error(asio::use_awaitable, error));
    if (error) {
        co_return std::unexpected(FramingError{
            FramingErrorKind::Stream,
            std::format("header: {}", error.message()),
        });
    }

    auto header = ParseHeader(headerBytes, expected);
    if (!header) {
        co_return std::unexpected(std::move(header.error()));
    }

    std::string payload(static_cast<std::size_t>(header->length), '\0');
    if (!payload.empty()) {
        error = {};
        co_await asio::async_read(stream, asio::buffer(payload),
                                  asio::redirect_error(asio::use_awaitable, error));
        if (error) {
            co_return std::unexpected(FramingError{
                FramingErrorKind::Stream,
                std::format("payload: {}", error.message()),
            });
        }
    }

    co_return Message{.type = header->type, .payload = std::move(payload)};
}

/// Write one complete message: the 16-byte header followed by the payload.
/// Rejects oversized payloads and known types travelling the wrong direction
/// before touching the stream.
template <typename Stream>
[[nodiscard]] auto WriteMessage(Stream& stream, Direction direction, const Message& message)
    -> asio::awaitable<std::expected<void, FramingError>> {
    if (message.payload.size() > kMaxPayloadBytes) {
        co_return std::unexpected(FramingError{
            FramingErrorKind::LengthTooLarge,
            std::format("payload {} bytes exceeds the {} byte cap", message.payload.size(),
                        kMaxPayloadBytes),
        });
    }
    if (const auto known = DirectionOf(message.type); known && *known != direction) {
        co_return std::unexpected(FramingError{
            FramingErrorKind::WrongDirection,
            std::format("type {:#010x} does not travel this direction", message.type),
        });
    }

    const Header header{
        .direction = direction,
        .flags = 0,
        .type = message.type,
        .length = static_cast<std::uint64_t>(message.payload.size()),
    };
    const auto headerBytes = EncodeHeader(header);
    const std::array<asio::const_buffer, 2> buffers{
        asio::buffer(headerBytes),
        asio::buffer(message.payload),
    };

    asio::error_code error{};
    co_await asio::async_write(stream, buffers, asio::redirect_error(asio::use_awaitable, error));
    if (error) {
        co_return std::unexpected(FramingError{
            FramingErrorKind::Stream,
            std::format("write: {}", error.message()),
        });
    }

    co_return std::expected<void, FramingError>{};
}

} // namespace Clavix::Protocol

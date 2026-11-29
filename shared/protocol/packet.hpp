#pragma once

#include "message.hpp"

#include <optional>
#include <variant>

namespace mo::protocol {

using Packet = std::variant<Handshake, HandshakeAck, Ping, Pong, SnapshotProbe, StateSnapshot>;
inline constexpr std::size_t max_control_packet_bytes = 32;
inline constexpr std::size_t max_snapshot_packet_bytes = 16 * 1024;
inline constexpr std::size_t max_snapshot_entities = 256;

[[nodiscard]] bool encode_packet(Writer&, const Handshake&);
[[nodiscard]] bool encode_packet(Writer&, const HandshakeAck&);
[[nodiscard]] bool encode_packet(Writer&, const Ping&);
[[nodiscard]] bool encode_packet(Writer&, const Pong&);
[[nodiscard]] bool encode_packet(Writer&, const SnapshotProbe&);
[[nodiscard]] bool encode_packet(Writer&, const StateSnapshot&);
[[nodiscard]] std::optional<Packet> decode_packet(std::span<const std::byte>);

} // mo::protocol 네임스페이스 끝

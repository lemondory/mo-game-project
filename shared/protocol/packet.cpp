#include "packet.hpp"
#include "game.pb.h"
#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/wire_format_lite.h>
#include <limits>
#include <string>
#include <unordered_set>

namespace mo::protocol {
namespace {
namespace pb = mo::wire;
using google::protobuf::io::CodedInputStream;
constexpr int recursion_limit = 16;

template<class T> bool parse(std::span<const std::byte> bytes, T& message) {
    CodedInputStream input(reinterpret_cast<const std::uint8_t*>(bytes.data()), static_cast<int>(bytes.size()));
    input.SetTotalBytesLimit(static_cast<int>(max_snapshot_packet_bytes));
    input.SetRecursionLimit(recursion_limit);
    return message.ParseFromCodedStream(&input) && input.ConsumedEntireMessage();
}
template<class T> bool write(Writer& writer, MessageId id, const T& message, std::size_t limit = max_control_packet_bytes) {
    const auto size = message.ByteSizeLong();
    if (size > limit - 2) return false;
    std::string body;
    if (!message.SerializeToString(&body)) return false;
    return writer.u16(static_cast<std::uint16_t>(id)) && writer.bytes(std::as_bytes(std::span(body)));
}
bool actor_valid(const EntityState& entity) {
    return entity.id.valid() && entity.x >= -1'000'000 && entity.x <= 1'000'000 &&
        entity.y >= -1'000'000 && entity.y <= 1'000'000 && entity.height >= 0 && entity.height <= 1'000'000 &&
        entity.hp <= 1'000'000 && entity.state >= ActorState::idle && entity.state <= ActorState::attacking;
}
// generated parser가 개체 객체를 만들기 전에 개수 상한을 검사한다.
bool snapshot_count_valid(std::span<const std::byte> bytes) {
    CodedInputStream input(reinterpret_cast<const std::uint8_t*>(bytes.data()), static_cast<int>(bytes.size()));
    input.SetTotalBytesLimit(static_cast<int>(max_snapshot_packet_bytes));
    input.SetRecursionLimit(recursion_limit);
    std::size_t count = 0;
    while (const auto tag = input.ReadTag()) {
        if ((tag >> 3) == 3 && (tag & 7) == 2 && ++count > max_snapshot_entities) return false;
        if (!google::protobuf::internal::WireFormatLite::SkipField(&input, tag)) return false;
    }
    return input.ConsumedEntireMessage();
}
} // 익명 네임스페이스 끝

bool encode_packet(Writer& writer, const Handshake& value) {
    pb::Handshake out;
    out.set_version(value.version); out.set_client_nonce(value.client_nonce); out.set_build_id(value.build_id);
    return write(writer, MessageId::handshake, out);
}
bool encode_packet(Writer& writer, const HandshakeAck& value) {
    if (value.status > HandshakeStatus::rejected) return false;
    pb::HandshakeAck out;
    out.set_status(static_cast<pb::HandshakeStatus>(value.status));
    out.set_server_version(value.server_version); out.set_session(value.session.raw());
    return write(writer, MessageId::handshake_ack, out);
}
bool encode_packet(Writer& writer, const Ping& value) {
    pb::Ping out; out.set_sent_at_us(value.sent_at_us);
    return write(writer, MessageId::ping, out);
}
bool encode_packet(Writer& writer, const Pong& value) {
    pb::Pong out; out.set_echoed_sent_at_us(value.echoed_sent_at_us); out.set_replied_at_us(value.replied_at_us);
    return write(writer, MessageId::pong, out);
}
bool encode_packet(Writer& writer, const SnapshotProbe& value) {
    if (!value.entity_count || value.entity_count > max_snapshot_entities) return false;
    pb::SnapshotProbe out; out.set_request_id(value.request_id); out.set_entity_count(value.entity_count);
    return write(writer, MessageId::snapshot_probe, out);
}
bool encode_packet(Writer& writer, const StateSnapshot& value) {
    if (value.entities.size() > max_snapshot_entities) return false;
    pb::StateSnapshot out; out.set_server_tick(value.server_tick); out.set_processed_input_seq(value.processed_input_seq);
    std::unordered_set<EntityId> ids;
    for (const auto& entity : value.entities) {
        if (!actor_valid(entity) || !ids.insert(entity.id).second) return false;
        auto* e = out.add_entities();
        e->set_entity_id(entity.id.raw()); e->set_x(entity.x); e->set_y(entity.y); e->set_height(entity.height);
        e->set_hp(entity.hp); e->set_state(static_cast<pb::ActorState>(entity.state));
    }
    return write(writer, MessageId::state_snapshot, out, max_snapshot_packet_bytes);
}

std::optional<Packet> decode_packet(std::span<const std::byte> bytes) {
    if (bytes.size() < 2 || bytes.size() > max_snapshot_packet_bytes) return std::nullopt;
    Reader header(bytes.first(2));
    std::uint16_t raw{};
    if (!header.u16(raw)) return std::nullopt;
    const auto id = static_cast<MessageId>(raw);
    if (!valid(id) || (id != MessageId::state_snapshot && bytes.size() > max_control_packet_bytes)) return std::nullopt;
    const auto body = bytes.subspan(2);
    switch (id) {
    case MessageId::handshake: {
        pb::Handshake in;
        if (!parse(body, in) || !in.has_version() || !in.has_client_nonce() || !in.has_build_id() ||
            in.version() > std::numeric_limits<std::uint16_t>::max()) return std::nullopt;
        return Handshake{static_cast<std::uint16_t>(in.version()), in.client_nonce(), in.build_id()};
    }
    case MessageId::handshake_ack: {
        pb::HandshakeAck in;
        if (!parse(body, in) || !in.has_status() || !in.has_server_version() || !in.has_session() ||
            !pb::HandshakeStatus_IsValid(in.status()) ||
            in.server_version() > std::numeric_limits<std::uint16_t>::max()) return std::nullopt;
        return HandshakeAck{static_cast<HandshakeStatus>(in.status()),
                            static_cast<std::uint16_t>(in.server_version()), SessionId{in.session()}};
    }
    case MessageId::ping: {
        pb::Ping in;
        if (!parse(body, in) || !in.has_sent_at_us()) return std::nullopt;
        return Ping{in.sent_at_us()};
    }
    case MessageId::pong: {
        pb::Pong in;
        if (!parse(body, in) || !in.has_echoed_sent_at_us() || !in.has_replied_at_us()) return std::nullopt;
        return Pong{in.echoed_sent_at_us(), in.replied_at_us()};
    }
    case MessageId::snapshot_probe: {
        pb::SnapshotProbe in;
        if (!parse(body, in) || !in.has_request_id() || !in.has_entity_count() ||
            !in.entity_count() || in.entity_count() > max_snapshot_entities) return std::nullopt;
        return SnapshotProbe{in.request_id(), in.entity_count()};
    }
    case MessageId::state_snapshot: {
        if (!snapshot_count_valid(body)) return std::nullopt;
        pb::StateSnapshot in;
        if (!parse(body, in) || !in.has_server_tick() || !in.has_processed_input_seq()) return std::nullopt;
        StateSnapshot out{in.server_tick(), in.processed_input_seq(), {}};
        out.entities.reserve(static_cast<std::size_t>(in.entities_size()));
        std::unordered_set<EntityId> ids;
        for (const auto& e : in.entities()) {
            if (!e.has_entity_id() || !e.has_x() || !e.has_y() || !e.has_height() || !e.has_hp() || !e.has_state() ||
                !pb::ActorState_IsValid(e.state()) || e.state() == pb::ACTOR_UNSPECIFIED) return std::nullopt;
            EntityState value{EntityId{e.entity_id()}, e.x(), e.y(), e.height(), e.hp(), static_cast<ActorState>(e.state())};
            if (!actor_valid(value) || !ids.insert(value.id).second) return std::nullopt;
            out.entities.push_back(value);
        }
        return out;
    }
    }
    return std::nullopt;
}
} // mo::protocol 네임스페이스 끝

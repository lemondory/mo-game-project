#include "packet.hpp"
#include "game.pb.h"
#include <array>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace p = mo::protocol;
namespace proto = mo::wire;
namespace {
void check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }
template<class T> auto encode(const T& value) {
    std::array<std::byte, p::max_snapshot_packet_bytes> buffer{};
    p::Writer writer(buffer);
    check(p::encode_packet(writer, value), "encode failed");
    return std::vector<std::byte>(writer.view().begin(), writer.view().end());
}
template<class T> auto raw(std::uint16_t id, const T& value) {
    const auto body = value.SerializeAsString();
    std::vector<std::byte> bytes(body.size() + 2);
    p::Writer writer(bytes);
    check(writer.u16(id) && writer.bytes(std::as_bytes(std::span(body))), "raw encode failed");
    return bytes;
}
proto::StateSnapshot snapshot() {
    proto::StateSnapshot value;
    value.set_server_tick(0); value.set_processed_input_seq(UINT64_MAX);
    auto* actor = value.add_entities();
    actor->set_entity_id(UINT64_MAX); actor->set_x(-1000000); actor->set_y(1000000);
    actor->set_height(0); actor->set_hp(0); actor->set_state(proto::ACTOR_MOVING);
    return value;
}
void interop() {
    const auto bytes = encode(p::Ping{0});
    const std::vector<std::byte> golden{std::byte{3}, std::byte{0}, std::byte{9},
        std::byte{0},std::byte{0},std::byte{0},std::byte{0},std::byte{0},std::byte{0},std::byte{0},std::byte{0}};
    check(bytes == golden, "wire v2 golden Ping changed");
    auto value = snapshot();
    const auto decoded = p::decode_packet(raw(5, value));
    check(decoded.has_value(), "generated message rejected");
    const auto& dto = std::get<p::StateSnapshot>(*decoded);
    check(dto.entities[0].id.raw() == UINT64_MAX && dto.entities[0].x == -1000000 &&
          dto.processed_input_seq == UINT64_MAX, "precision lost");
    const auto back = encode(dto);
    proto::StateSnapshot peer;
    check(peer.ParseFromArray(back.data() + 2, static_cast<int>(back.size() - 2)), "generated reader rejected adapter");
    check(peer.SerializeAsString() == value.SerializeAsString(), "interop fields changed");
}
void fields() {
    proto::Handshake hello; hello.set_version(p::wire_version); hello.set_build_id(1);
    check(!p::decode_packet(raw(1, hello)), "missing nonce accepted");
    hello.set_client_nonce(0);
    check(p::decode_packet(raw(1, hello)).has_value(), "explicit zero rejected");
    hello.set_version(65536);
    check(!p::decode_packet(raw(1, hello)), "narrowed version accepted");
    check(!p::decode_packet(raw(3, proto::Ping{})), "missing Ping timestamp accepted");
    auto value = snapshot(); value.mutable_entities(0)->clear_x();
    check(!p::decode_packet(raw(5, value)), "missing position accepted");
    value = snapshot(); value.clear_server_tick();
    check(!p::decode_packet(raw(5, value)), "missing tick accepted");
    const std::array<std::byte, 16> legacy{std::byte{1}, std::byte{0}, std::byte{1}};
    check(!p::decode_packet(legacy), "legacy fixed layout accepted");
}
void validation() {
    const std::vector<std::function<void(proto::EntityState&)>> invalid{
        [](auto& e) { e.set_entity_id(0); }, [](auto& e) { e.set_x(1000001); },
        [](auto& e) { e.set_y(-1000001); }, [](auto& e) { e.set_height(-1); },
        [](auto& e) { e.set_hp(1000001); }, [](auto& e) { e.set_state(proto::ACTOR_UNSPECIFIED); },
        [](auto& e) { e.set_state(static_cast<proto::ActorState>(99)); }};
    for (auto& mutate : invalid) {
        auto value = snapshot(); mutate(*value.mutable_entities(0));
        check(!p::decode_packet(raw(5, value)), "invalid actor accepted");
    }
    auto value = snapshot(); const auto actor = value.entities(0); *value.add_entities() = actor;
    check(!p::decode_packet(raw(5, value)), "duplicate id accepted");
    for (const auto count : {0u, 257u, UINT32_MAX}) {
        proto::SnapshotProbe probe; probe.set_request_id(0); probe.set_entity_count(count);
        check(!p::decode_packet(raw(0xF001, probe)), "invalid probe accepted");
        std::array<std::byte, 32> bytes{}; p::Writer writer(bytes);
        check(!p::encode_packet(writer, p::SnapshotProbe{0, count}), "invalid probe encoded");
    }
}
void limits() {
    auto value = snapshot(); value.clear_entities();
    for (int i = 0; i < 257; ++i) value.add_entities();
    check(!p::decode_packet(raw(5, value)), "excess repeated entries accepted");
    std::vector<std::byte> too_large(p::max_snapshot_packet_bytes + 1);
    check(!p::decode_packet(too_large), "oversized packet accepted");
    auto deep = raw(5, snapshot());
    for (int i = 0; i < 32; ++i) deep.push_back(std::byte{0x53}); // unknown field 10 group
    for (int i = 0; i < 32; ++i) deep.push_back(std::byte{0x54});
    check(!p::decode_packet(deep), "recursion limit bypassed");
    std::array<std::byte, 10> tiny{}; p::Writer writer(tiny);
    check(!p::encode_packet(writer, p::Ping{1}) && writer.overflowed(), "short writer accepted");
}
void compatibility() {
    auto bytes = encode(p::Ping{0}); bytes.push_back(std::byte{0x50}); bytes.push_back(std::byte{1});
    check(p::decode_packet(bytes).has_value(), "unknown field rejected");
    bytes.push_back(std::byte{0});
    check(!p::decode_packet(bytes), "invalid tag accepted");
    auto full = raw(5, snapshot());
    // Truncations inside the only entity must fail; its complete absence is a valid empty snapshot.
    for (std::size_t size = 21; size < full.size(); ++size)
        check(!p::decode_packet(std::span(full).first(size)), "truncated entity accepted");
}
void sizes() {
    for (const auto count : {0u, 1u, 8u, 64u, 256u}) {
        p::StateSnapshot value{UINT64_MAX, 0, {}};
        for (unsigned i = 0; i < count; ++i)
            value.entities.push_back({p::EntityId{i + 1}, -1000000, 1000000, 1000000, 1000000, p::ActorState::attacking});
        const auto bytes = encode(value); const auto result = p::decode_packet(bytes);
        check(result && std::get<p::StateSnapshot>(*result) == value, "snapshot round trip changed");
        std::cout << count << " entities: " << bytes.size() << " packet bytes\n";
    }
}
}
int main(int argc, char** argv) {
    try {
        const std::string name = argc == 2 ? argv[1] : "";
        if (name == "interop") interop(); else if (name == "fields") fields();
        else if (name == "validation") validation(); else if (name == "limits") limits();
        else if (name == "compatibility") compatibility(); else if (name == "sizes") sizes();
        else throw std::runtime_error("unknown test");
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

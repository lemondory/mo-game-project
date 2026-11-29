#include "codec.hpp"
#include "framing.hpp"
#include "ids.hpp"
#include "loopback.hpp"
#include "packet.hpp"
#include "game.pb.h"
#include "quantize.hpp"
#include "wire.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mo;
using namespace mo::protocol;
using namespace mo::transport;

namespace {

void check(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

template <typename T>
std::vector<std::byte> encoded(const T& value) {
    std::array<std::byte, 256> storage{};
    Writer writer(storage);
    if constexpr (std::is_same_v<T, Header>) check(encode(writer, value), "header encode");
    else check(encode_packet(writer, value), "encode failed with room to spare");
    return {writer.view().begin(), writer.view().end()};
}

// 고정 리틀엔디안 배치다. 한 기기에서 뜬 캡처가 다른 기기에서도 같게 디코딩되어야 한다.
void wire_layout() {
    std::array<std::byte, 16> storage{};
    Writer writer(storage);
    check(writer.u32(0x01020304u), "u32 write");
    const auto view = writer.view();
    check(view.size() == 4, "u32 must occupy exactly 4 bytes");
    check(std::to_integer<int>(view[0]) == 0x04 && std::to_integer<int>(view[1]) == 0x03 &&
              std::to_integer<int>(view[2]) == 0x02 && std::to_integer<int>(view[3]) == 0x01,
          "u32 must be little-endian on every platform");

    Reader reader(view);
    std::uint32_t value{};
    check(reader.u32(value) && value == 0x01020304u, "u32 round trip");
    check(reader.done(), "reader should be exhausted");
}

// 공간이 모자란 writer는 버퍼 밖에 쓰지 않고 그 사실을 알린다.
void writer_bounds() {
    std::array<std::byte, 3> storage{};
    Writer writer(storage);
    check(writer.u16(0x1122), "first write fits");
    check(!writer.u32(0), "oversized write must be refused");
    check(writer.overflowed(), "overflow must be visible to the caller");
    check(writer.written() == 2, "refused write must not advance the cursor");
}

// 모든 짧은 읽기를 잡아낸다. 메시지를 어느 길이에서 잘라도 실패해야 한다.
void reader_rejects_truncation() {
    const auto full = encoded(Handshake{wire_version, 0xDEADBEEFCAFEF00Dull, 42});
    for (std::size_t size = 0; size < full.size(); ++size)
        check(!decode_packet(std::span(full).first(size)), "truncated packet accepted");
    const auto packet = decode_packet(full);
    check(packet && std::get<Handshake>(*packet).client_nonce == 0xDEADBEEFCAFEF00Dull, "full handshake");
}
void reader_rejects_trailing_bytes() {
    auto bytes = encoded(Ping{12345});
    bytes.push_back(std::byte{0}); // protobuf tag 0은 유효한 필드가 아니다.
    check(!decode_packet(bytes), "invalid trailing tag accepted");
}
void unknown_values_rejected() {
    auto bytes = encoded(Ping{1}); bytes[0] = std::byte{99};
    check(!decode_packet(bytes), "unknown id accepted");
    for (int raw = 0; raw < 256; ++raw) {
        mo::wire::HandshakeAck ack;
        ack.set_status(static_cast<mo::wire::HandshakeStatus>(raw));
        ack.set_server_version(wire_version); ack.set_session(1);
        const auto body = ack.SerializeAsString();
        std::array<std::byte, 64> buffer{}; Writer writer(buffer);
        check(writer.u16(2) && writer.bytes(std::as_bytes(std::span(body))), "encode raw ACK");
        check(decode_packet(writer.view()).has_value() == (raw <= 3), "unknown enum accepted");
    }
    std::array<std::byte, 64> buffer{}; Writer writer(buffer);
    check(!encode_packet(writer, HandshakeAck{static_cast<HandshakeStatus>(200), wire_version, SessionId{1}}),
          "invalid enum encoded");
}
void all_messages_round_trip() {
    const auto ack = decode_packet(encoded(HandshakeAck{HandshakeStatus::accepted, wire_version, SessionId{55}}));
    check(ack && std::get<HandshakeAck>(*ack).session == SessionId{55}, "ACK round trip");
    const auto pong = decode_packet(encoded(Pong{111, 222}));
    check(pong && std::get<Pong>(*pong).echoed_sent_at_us == 111 && std::get<Pong>(*pong).replied_at_us == 222,
          "Pong round trip");
}
void strong_ids_survive_round_trip() {
    static_assert(!std::is_convertible_v<SessionId, EntityId>);
    static_assert(!std::is_convertible_v<std::uint64_t, SessionId>);
    const auto packet = decode_packet(encoded(HandshakeAck{HandshakeStatus::accepted, wire_version,
                                                         SessionId{0xFFFFFFFFFFFFFFFFull}}));
    check(packet && std::get<HandshakeAck>(*packet).session == SessionId{0xFFFFFFFFFFFFFFFFull}, "max id lost");
}

void quantization_rejects_bad_values() {
    std::int64_t out = 0;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    check(!mo::protocol::finite(nan) && !mo::protocol::finite(inf),
          "NaN and infinity are not finite");
    check(!quantize(nan, 1000.0, -1000000, 1000000, out), "NaN must not quantize");
    check(!quantize(inf, 1000.0, -1000000, 1000000, out), "infinity must not quantize");
    check(!quantize(1.0, 0.0, -1000, 1000, out), "a non-positive scale is a programming error");

    // 범위를 벗어난 값은 프로토콜 오류이며 잘라 맞출 대상이 아니다. 잘라 맞추면 그
    // 값이 가리키는 대상을 말없이 옮기게 된다.
    check(!quantize(5000.0, 1000.0, -1000000, 1000000, out), "out of range must fail");
    check(quantize(1.2345, 1000.0, -1000000, 1000000, out), "in range succeeds");
    check(out == 1234 || out == 1235, "value lands on the grid");
    check(std::abs(dequantize(out, 1000.0) - 1.2345) < 0.001, "round trip within one step");

    // 각도는 순환하므로 16비트 값 전부가 유효한 방향이다.
    check(quantize_turn(0.0) == 0, "zero degrees");
    check(quantize_turn(360.0) == 0, "a full turn wraps to zero");
    check(quantize_turn(-90.0) == quantize_turn(270.0), "negative angles wrap");
    for (double degrees = 0.0; degrees < 360.0; degrees += 7.5) {
        const auto raw = quantize_turn(degrees);
        check(std::abs(dequantize_turn(raw) - degrees) < 0.01, "angle round trip");
    }
    check(quantize_turn(nan) == 0, "NaN angle falls back instead of producing garbage");

    // INT64_MAX는 double로 정확히 표현되지 않아 2^63으로 반올림되므로, double 공간에서
    // 비교하면 변환할 수 없는 값이 통과했다.
    constexpr auto int64_max = std::numeric_limits<std::int64_t>::max();
    constexpr auto int64_min = std::numeric_limits<std::int64_t>::min();
    check(!quantize(9223372036854775808.0, 1.0, int64_min, int64_max, out),
          "2^63 is outside int64 and must be refused");
    // 2^63 부근의 double은 간격이 2048이라, -2^63 바로 아래의 표현 가능한 값은
    // -2^63 - 2048이다. -2^63 - 1은 다시 -2^63으로 반올림된다.
    check(!quantize(-9223372036854777856.0, 1.0, int64_min, int64_max, out),
          "the first representable value below -2^63 must be refused");
    check(!quantize(1e30, 1.0, int64_min, int64_max, out), "far out of range must be refused");
    check(quantize(-9223372036854775808.0, 1.0, int64_min, int64_max, out) &&
              out == int64_min,
          "the exactly representable lower edge is accepted");
    check(!quantize(1e300, 1e300, int64_min, int64_max, out),
          "an overflowing product must be refused");
}

std::vector<std::byte> payload_of(std::size_t size, std::byte fill) {
    return std::vector<std::byte>(size, fill);
}

// 스트림에는 메시지 경계가 없다. 한 바이트씩 흘려 넣어도 쓴 프레임이 순서 그대로
// 나와야 한다.
void framing_reassembles_split_streams() {
    std::vector<std::byte> stream;
    const std::vector<std::vector<std::byte>> frames{
        payload_of(0, std::byte{0}),
        payload_of(1, std::byte{0xAA}),
        payload_of(300, std::byte{0xBB}),
        payload_of(7, std::byte{0xCC}),
    };
    for (const auto& frame : frames) {
        check(write_frame(stream, frame, 1024), "write_frame");
    }

    FrameAssembler assembler(1024);
    std::vector<std::vector<std::byte>> received;
    for (const auto byte : stream) {
        const std::array<std::byte, 1> one{byte};
        check(assembler.push(one), "push one byte");
        std::span<const std::byte> frame;
        while (assembler.next_frame(frame) == FrameResult::frame) {
            received.emplace_back(frame.begin(), frame.end());
        }
    }
    check(received.size() == frames.size(), "frame count after byte-wise delivery");
    for (std::size_t i = 0; i < frames.size(); ++i) {
        check(received[i] == frames[i], "frame content after byte-wise delivery");
    }
}

// 상한을 넘는 길이 선언은 스트림을 다시 맞출 수 없게 만든다. 건너뛰지 않고 링크를
// 사용 불가 상태로 표시한다.
void framing_rejects_oversized_frames() {
    FrameAssembler assembler(16);
    std::vector<std::byte> stream;
    for (std::size_t i = 0; i < length_prefix_bytes; ++i) {
        stream.push_back(static_cast<std::byte>((1000u >> (8 * i)) & 0xFF));
    }
    check(assembler.push(stream), "push oversized header");
    std::span<const std::byte> frame;
    check(assembler.next_frame(frame) == FrameResult::too_large, "oversized frame must be rejected");
    check(assembler.poisoned(), "link must be marked unusable");
    check(!assembler.push(stream), "a poisoned assembler accepts no more bytes");

    std::vector<std::byte> out;
    check(!write_frame(out, payload_of(17, std::byte{1}), 16), "sender must refuse oversized frame");
    check(out.empty(), "refused frame must write nothing");
}

// 오래 유지되는 연결에서 버퍼에 쌓인 바이트가 무한히 늘어나면 안 된다.
void framing_reclaims_buffer() {
    FrameAssembler assembler(64);
    for (int round = 0; round < 1000; ++round) {
        std::vector<std::byte> stream;
        check(write_frame(stream, payload_of(32, std::byte{0x5A}), 64), "write");
        check(assembler.push(stream), "push");
        std::span<const std::byte> frame;
        check(assembler.next_frame(frame) == FrameResult::frame, "frame");
        check(frame.size() == 32, "frame size");
    }
    check(assembler.buffered() == 0, "consumed bytes must be reclaimed");
}

// 모든 읽기를 쪼개는 링크 위에서 같은 인코딩·디코딩 경로를 지나간다. 프레이밍과
// 메시지 디코딩의 조합을 끝에서 끝까지 확인하기 위해서다.
void loopback_delivers_messages() {
    LoopbackConfig config;
    config.chunk_bytes = 3; // 모든 프레임이 쪼개져 도착하도록 강제한다.
    LoopbackLink link(config);

    const Handshake hello{wire_version, 777, 9};
    const auto hello_bytes = encoded(hello);
    check(link.first().send(hello_bytes) == SendStatus::sent, "send handshake");

    std::vector<std::vector<std::byte>> received;
    while (link.pump() != 0) {
        link.second().receive(received, 8);
    }
    link.second().receive(received, 8);
    check(received.size() == 1, "exactly one frame delivered");

    const auto out = decode_packet(received[0]);
    check(out && std::get<Handshake>(*out).client_nonce == hello.client_nonce, "decode after split delivery");
}

// 느린 수신자 때문에 한 상대가 무한정 메모리를 쓰게 두면 안 된다.
void loopback_applies_backpressure() {
    LoopbackConfig config;
    config.send_buffer_bytes = 64;
    LoopbackLink link(config);

    int sent = 0;
    SendStatus status = SendStatus::sent;
    while (sent < 100) {
        status = link.first().send(payload_of(16, std::byte{1}));
        if (status != SendStatus::sent) {
            break;
        }
        ++sent;
    }
    check(status == SendStatus::would_block, "full send buffer must report would_block");
    check(sent > 0 && sent < 100, "some frames sent before the limit");

    check(link.first().send(payload_of(70 * 1024, std::byte{1})) == SendStatus::too_large,
          "oversized payload must be refused by the link");
}

// 프레이밍은 경계를 복원한다. 손상은 탐지하지 못하며 테스트도 그렇게 말해야 한다.
// 길이 접두사는 프레임이 어디서 끝나는지 알려줄 뿐 내용이 온전한지는 말하지 않는다.
// 무결성은 보안 계층에서 온다.
void framing_does_not_provide_integrity() {
    // 형식이 유효한 payload 값 변경은 프레이밍과 protobuf가 인증하지 않는다.
    auto bytes = encoded(Ping{1});
    bytes[3] = std::byte{2}; // u16 ID, fixed64 field tag 뒤의 값
    LoopbackLink link;
    check(link.first().send(bytes) == SendStatus::sent, "send altered packet");
    while (link.pump()) {}
    std::vector<std::vector<std::byte>> received;
    link.second().receive(received, 8);
    check(received.size() == 1, "altered frame lost");
    const auto packet = decode_packet(received[0]);
    check(packet && std::get<Ping>(*packet).sent_at_us == 2, "framing unexpectedly authenticates payload");
}

void receive_buffer_is_bounded() {
    FrameAssembler assembler(16, 64);
    check(assembler.capacity() == 64, "capacity starts at the configured bound");
    const std::vector<std::byte> too_much(65, std::byte{1});
    check(!assembler.push(too_much), "a push beyond capacity must be refused");
    check(assembler.buffered() == 0, "a refused push must consume nothing");

    LoopbackConfig config;
    config.max_payload = 16;
    config.send_buffer_bytes = 64;
    config.receive_buffer_bytes = 64;
    LoopbackLink link(config);

    int accepted = 0;
    for (int i = 0; i < 256; ++i) {
        if (link.first().send(payload_of(16, std::byte{1})) != SendStatus::sent) {
            break;
        }
        ++accepted;
        link.pump(); // 상대는 receive()를 부르지 않는다.
    }
    check(accepted < 256, "a peer that never reads must eventually stall the sender");
    check(!link.second().faulted(), "backpressure is not a fault; the link stays usable");

    // 비워주면 다시 흐른다. 이 점이 연결을 끊는 것과 역압을 가르는 차이다.
    std::vector<std::vector<std::byte>> received;
    check(link.second().receive(received, 100) > 0, "buffered frames are readable");
    link.pump();
    check(link.first().send(payload_of(16, std::byte{1})) == SendStatus::sent,
          "sending resumes once the reader catches up");
}

} // 익명 네임스페이스 끝

int main(int argc, char** argv) {
    const std::vector<std::pair<std::string, std::function<void()>>> cases{
        {"wire_layout", wire_layout},
        {"writer_bounds", writer_bounds},
        {"truncation", reader_rejects_truncation},
        {"trailing", reader_rejects_trailing_bytes},
        {"unknown_values", unknown_values_rejected},
        {"round_trip", all_messages_round_trip},
        {"strong_ids", strong_ids_survive_round_trip},
        {"quantization", quantization_rejects_bad_values},
        {"framing_split", framing_reassembles_split_streams},
        {"framing_oversized", framing_rejects_oversized_frames},
        {"framing_buffer", framing_reclaims_buffer},
        {"loopback_delivery", loopback_delivers_messages},
        {"loopback_backpressure", loopback_applies_backpressure},
        {"loopback_integrity_limit", framing_does_not_provide_integrity},
        {"receive_bound", receive_buffer_is_bounded}};
    try {
        check(argc == 2, "provide a test case name");
        for (const auto& [name, test] : cases) {
            if (name == argv[1]) {
                test();
                std::cout << "PASS " << name << '\n';
                return 0;
            }
        }
        throw std::runtime_error("unknown test case");
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

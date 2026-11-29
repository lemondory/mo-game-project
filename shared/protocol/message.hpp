#pragma once

// 내부 C++ 메시지다. 전송 본문은 schema/game.proto에서 생성한 타입으로 변환한다.
//
// 제어 메시지와 검사용 스냅샷을 지원한다. 게임 명령·전투 규칙은 아직 없다.
// 메시지 ID와 배포한 protobuf 필드 번호는 재사용하지 않는다.
// v2는 protobuf 본문을 사용한다. v1 고정 배치와 호환되지 않는다.
// 알 수 없는 protobuf 필드는 크기·깊이 제한 안에서 허용하되 ID·필수 필드·값은 검증한다.

#include "codec.hpp"
#include "ids.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace mo::protocol {

// 연결마다 handshake에서 한 번 협상하고 패킷마다 싣지 않는다. 한 연결 안에서
// 버전이 바뀌지 않으므로, 반복해 보내면 모든 입력과 snapshot에서 대역폭만 쓴다.
inline constexpr std::uint16_t wire_version = 2;

// 이보다 큰 프레임은 메모리를 할당하기 전에 거절한다.
inline constexpr std::uint32_t max_payload_bytes = 64 * 1024;

// 0은 배정하지 않는다. 0으로 채운 버퍼가 유효한 메시지가 되지 않게 하기 위해서다.
enum class MessageId : std::uint16_t {
    handshake = 1,
    handshake_ack = 2,
    ping = 3,
    pong = 4,
    state_snapshot = 5,
    snapshot_probe = 0xF001,
};

template <>
struct enum_traits<MessageId> {
    static constexpr std::array values{MessageId::handshake, MessageId::handshake_ack,
                                       MessageId::ping, MessageId::pong, MessageId::state_snapshot, MessageId::snapshot_probe};
};

enum class HandshakeStatus : std::uint8_t {
    accepted = 0,
    version_mismatch = 1,
    build_mismatch = 2,
    rejected = 3,
};

template <>
struct enum_traits<HandshakeStatus> {
    static constexpr std::array values{HandshakeStatus::accepted,
                                       HandshakeStatus::version_mismatch,
                                       HandshakeStatus::build_mismatch,
                                       HandshakeStatus::rejected};
};

bool valid(MessageId id);

// 모든 프레임이 이것으로 시작한다. id가 나머지를 어떻게 읽을지 결정한다.
struct Header {
    MessageId id{};

    template <typename Self, typename V>
    static void fields(Self& self, V& visit) {
        visit(self.id);
    }
};

struct Handshake {
    std::uint16_t version{wire_version};
    std::uint64_t client_nonce{};
    // 빌드 식별자다. 다른 규칙으로 컴파일된 클라이언트가 서버와 공유하지 않는 규칙으로
    // 플레이하게 두지 않고 접속 시점에 거절한다.
    std::uint32_t build_id{};
};

struct HandshakeAck {
    HandshakeStatus status{};
    std::uint16_t server_version{wire_version};
    SessionId session{};
};

// 보낸 쪽의 시각을 실어, 상대가 대기 중인 ping 목록을 들고 있지 않아도 왕복 시간을
// 잴 수 있게 한다.
struct Ping {
    std::uint64_t sent_at_us{};
};

struct Pong {
    std::uint64_t echoed_sent_at_us{};
    std::uint64_t replied_at_us{};
};

struct SnapshotProbe {
    std::uint64_t request_id{};
    std::uint32_t entity_count{};
};
enum class ActorState : std::uint8_t { idle = 1, moving = 2, attacking = 3 };
struct EntityState {
    EntityId id;
    std::int32_t x{}, y{}, height{};
    std::uint32_t hp{};
    ActorState state{ActorState::idle};
    friend bool operator==(const EntityState&, const EntityState&) = default;
};
struct StateSnapshot {
    std::uint64_t server_tick{}, processed_input_seq{};
    std::vector<EntityState> entities;
    friend bool operator==(const StateSnapshot&, const StateSnapshot&) = default;
};

} // mo::protocol 네임스페이스 끝

// 약어와 용어 설명
// ACK(Acknowledgment): 요청의 처리 결과를 알리는 응답. HandshakeAck는 연결 협상 결과를 담는다.
// ID(Identifier): 메시지 종류, 세션, build를 구분하는 식별자.
// us(Microseconds): 마이크로초를 나타내는 코드 표기. 1초의 1,000,000분의 1.
// 핸드셰이크(Handshake): 일반 메시지를 주고받기 전에 버전 등 연결 조건을 확인하는 절차.
// 디코더(Decoder): 전송 바이트를 메시지 필드로 해석하고 잘못된 형식을 거절하는 코드.
// 스냅샷(Snapshot): 특정 시점의 게임 상태를 전달하는 데이터.

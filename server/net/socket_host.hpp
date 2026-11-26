#pragma once

#include "socket_session.hpp"
#include <cpp_network/establishment.hpp>

namespace mo::net {

struct HostConfig {
    SocketConfig socket;
    cpp_network::ListenerConfig listener;
    std::size_t max_connections = 1024;
    std::size_t max_buffer_bytes = 64 * 1024 * 1024;
};
struct HostStats {
    std::uint64_t accepted{};
    std::uint64_t closed{};
    std::uint64_t accept_pauses{};
    std::size_t active{};
    std::size_t peak_active{};
    std::size_t reserved_buffer_bytes{};
    std::size_t peak_reserved_buffer_bytes{};
};
enum class HostCloseReason { local, listener_error, session_error, callback_error, id_exhausted };
struct HostResult {
    HostCloseReason reason;
    std::error_code error;
    HostStats stats;
};
struct HostCallbacks {
    // 콜백은 호스트의 strand에서 직렬 실행한다.
    // 선택 콜백. 해당 연결이 registry에서 제거되고 예산이 반환된 뒤 호출한다.
    std::function<void(protocol::SessionId, SocketResult)> on_session_closed{};
    // 필수 콜백. listener와 등록된 모든 세션의 종료 통지 뒤 정확히 한 번 호출한다.
    std::function<void(HostResult)> on_closed;
};

// 생성 시 bind/listen한다. start 이후 세션은 각각의 strand에서 실행한다.
// 연결마다 최악의 논리적 버퍼 용량을 예약해 전체 합산 상한을 보장한다.
// 여유가 없으면 accept를 중단한다. 커널 backlog의 TCP 접속은 handshake 승인이 아니다.
// start/close/stats는 여러 스레드에서 호출할 수 있다. 이동은 지원하지 않는다.
// 파괴와 공개 함수 호출은 겹치면 안 된다. 종료 완료까지 io_context를 실행해야 한다.
class SocketHost {
public:
    SocketHost(asio::any_io_executor executor, asio::ip::tcp::endpoint endpoint,
               HostConfig config, HostCallbacks callbacks);
    ~SocketHost();
    SocketHost(const SocketHost&) = delete;
    SocketHost& operator=(const SocketHost&) = delete;
    void start();
    // 수락을 멈추고 기존 연결을 즉시 취소한다. 수락된 송신의 drain을 보장하지 않는다.
    void close();
    [[nodiscard]] asio::ip::tcp::endpoint local_endpoint() const;
    [[nodiscard]] HostStats stats() const;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // mo::net 네임스페이스 끝

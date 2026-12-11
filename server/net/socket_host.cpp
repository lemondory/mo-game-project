#include "socket_host.hpp"

#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace mo::net {
namespace {
// 프로세스 내 여러 호스트가 같은 세션 ID를 배정해도 로그에서 구분한다.
std::atomic<std::uint64_t> next_log_host_id{1};
std::string_view reason_name(HostCloseReason reason) {
    switch (reason) {
    case HostCloseReason::local: return "local"; case HostCloseReason::listener_error: return "listener_error";
    case HostCloseReason::session_error: return "session_error"; case HostCloseReason::callback_error: return "callback_error";
    case HostCloseReason::id_exhausted: return "id_exhausted";
    }
    return "unknown";
}
} // namespace

struct SocketHost::Impl : std::enable_shared_from_this<Impl> {
    const asio::any_io_executor executor;
    SerialExecutor serial;
    const HostConfig config;
    const std::uint64_t log_host_id{next_log_host_id.fetch_add(1)};
    const std::size_t reservation;
    const std::size_t capacity;
    HostCallbacks callbacks;
    std::unique_ptr<cpp_network::Listener> listener;
    std::unordered_map<std::uint64_t, std::unique_ptr<SocketSession>> sessions;
    // 비동기 핸들러가 종료까지 host를 유지한다. 실행 문맥 파괴 시 핸들러도 해제된다.
    // listener/session 콜백에는 weak 참조만 남겨 객체끼리 소유권 순환을 만들지 않는다.
    asio::steady_timer lifetime;
    bool lifetime_waiting = false;
    bool closing = false;
    bool listener_closed = false;
    bool accept_pending = false;
    bool finished = false;
    std::uint64_t next_id = 1;
    HostCloseReason reason = HostCloseReason::local;
    std::error_code error;
    std::atomic<bool> start_requested{false};
    std::atomic<bool> close_requested{false};
    HostStats current;
    mutable std::mutex stats_mutex;
    HostStats published;

    Impl(asio::any_io_executor execution, HostConfig settings, HostCallbacks handlers)
        : executor(std::move(execution)), serial(asio::make_strand(executor)), config(settings),
          reservation(socket_session_buffer_reservation(config.socket)),
          capacity(std::min(config.max_connections, config.max_buffer_bytes / reservation)),
          callbacks(std::move(handlers)), lifetime(serial) {
        if (!capacity || !callbacks.on_closed)
            throw std::invalid_argument("host needs room for one session and a close callback");
    }

    void emit(std::string_view event) {
        if (!config.socket.logger) return;
        log::Record record;
        record.level = reason == HostCloseReason::local ? log::Level::info : log::Level::error;
        record.event = log::Token(event); record.host_id = log_host_id;
        record.reason = log::Token(reason_name(reason)); record.error_code = error.value();
        if (error) record.error_category = log::Token(error.category().name());
        record.accepted = current.accepted; record.closed = current.closed;
        record.accept_pauses = current.accept_pauses; record.active = current.active;
        record.reserved_buffer_bytes = current.reserved_buffer_bytes;
        (void)config.socket.logger->write(record);
    }

    void attach(asio::ip::tcp::endpoint endpoint) {
        const auto weak = weak_from_this();
        listener = std::make_unique<cpp_network::Listener>(executor, endpoint, config.listener,
            cpp_network::ListenerCallbacks{
                [weak](cpp_network::SerialSocket socket) {
                    if (const auto self = weak.lock()) {
                        asio::post(self->serial, [self, socket = std::move(socket)]() mutable {
                            self->admit(std::move(socket));
                        });
                    }
                    // 호스트에 전달 중인 소켓도 한 개로 제한한다. admit에서만 재개한다.
                    return false;
                },
                [weak](cpp_network::ListenerResult result) {
                    if (const auto self = weak.lock()) {
                        asio::post(self->serial, [self, result] {
                            self->listener_closed = true;
                            self->stop(result.reason == cpp_network::ListenerCloseReason::local
                                ? HostCloseReason::local : HostCloseReason::listener_error, result.error);
                            self->finish();
                        });
                    }
                }});
    }

    void retain_until_closed() {
        if (lifetime_waiting || finished) return;
        lifetime_waiting = true;
        lifetime.expires_at(session::Time::max());
        lifetime.async_wait([self = shared_from_this()](std::error_code) {
            self->lifetime_waiting = false;
        });
    }

    void publish() {
        current.active = sessions.size();
        current.reserved_buffer_bytes = current.active * reservation; // capacity로 곱셈 overflow도 방지
        current.peak_active = std::max(current.peak_active, current.active);
        current.peak_reserved_buffer_bytes = std::max(current.peak_reserved_buffer_bytes,
                                                     current.reserved_buffer_bytes);
        std::lock_guard lock(stats_mutex);
        published = current;
    }

    bool has_room() const { return sessions.size() < capacity; }

    void resume_accept() {
        if (closing || close_requested || accept_pending || !has_room()) return;
        accept_pending = true;
        listener->resume();
    }

    void admit(SessionSocket socket) {
        accept_pending = false;
        if (closing || close_requested) { stop(HostCloseReason::local); return; }
        if (!next_id) { stop(HostCloseReason::id_exhausted); return; }
        if (!has_room()) return; // 방어 검사: 설정을 넘는 세션은 만들지 않는다.
        const auto id = next_id++;
        const auto weak = weak_from_this();
        try {
            auto settings = config.socket;
            settings.log_host_id = log_host_id;
            auto connection = std::make_unique<SocketSession>(std::move(socket), settings,
                protocol::SessionId{id}, id, [weak, id](SocketResult result) {
                    if (const auto self = weak.lock()) {
                        asio::post(self->serial, [self, id, result] { self->retire(id, result); });
                    }
                });
            auto* session = connection.get();
            sessions.emplace(id, std::move(connection));
            ++current.accepted;
            if (!has_room()) ++current.accept_pauses;
            publish();
            session->start();
        } catch (...) {
            stop(HostCloseReason::session_error);
            return;
        }
        resume_accept();
    }

    void retire(std::uint64_t id, SocketResult result) {
        // 종료된 ID를 재사용하지 않아 늦거나 중복된 통지가 새 세션을 제거하지 않는다.
        if (!sessions.erase(id)) return;
        ++current.closed;
        publish();
        if (callbacks.on_session_closed) {
            try { callbacks.on_session_closed(protocol::SessionId{id}, result); }
            catch (...) { stop(HostCloseReason::callback_error); }
        }
        resume_accept();
        finish();
    }

    void begin() {
        if (finished || closing) return;
        retain_until_closed();
        if (close_requested) { stop(HostCloseReason::local); return; }
        accept_pending = true;
        emit("host_started");
        listener->start();
    }

    void stop(HostCloseReason why, std::error_code failure = {}) {
        if (finished) return;
        retain_until_closed();
        if (!closing) {
            closing = true;
            reason = why;
            error = failure;
            emit("host_stopping");
            listener->close();
            for (auto& [id, session] : sessions) {
                (void)id;
                session->close();
            }
        }
        finish();
    }

    void finish() {
        if (finished || !closing || !listener_closed || !sessions.empty()) return;
        finished = true;
        lifetime.cancel();
        emit("host_closed");
        callbacks.on_session_closed = {};
        auto callback = std::move(callbacks.on_closed);
        try { callback(HostResult{reason, error, current}); } catch (...) {}
    }
};

SocketHost::SocketHost(asio::any_io_executor executor, asio::ip::tcp::endpoint endpoint,
                       HostConfig config, HostCallbacks callbacks)
    : impl_(std::make_shared<Impl>(std::move(executor), config, std::move(callbacks))) {
    impl_->attach(endpoint);
}
SocketHost::~SocketHost() { close(); }
void SocketHost::start() {
    if (impl_->start_requested.exchange(true)) return;
    asio::post(impl_->serial, [self = impl_] { self->begin(); });
}
void SocketHost::close() {
    if (impl_->close_requested.exchange(true)) return;
    asio::post(impl_->serial, [self = impl_] { self->stop(HostCloseReason::local); });
}
asio::ip::tcp::endpoint SocketHost::local_endpoint() const { return impl_->listener->local_endpoint(); }
HostStats SocketHost::stats() const {
    std::lock_guard lock(impl_->stats_mutex);
    return impl_->published;
}

} // mo::net 네임스페이스 끝

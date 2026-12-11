#include "socket_session.hpp"
#include "framing.hpp"
#include <asio/bind_executor.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <algorithm>
#include <atomic>
#include <limits>
#include <stdexcept>
#include <vector>

namespace mo::net {

namespace {
std::string_view reason_name(session::CloseReason reason) {
    using R = session::CloseReason;
    switch (reason) {
    case R::none: return "none"; case R::version_mismatch: return "version_mismatch";
    case R::build_mismatch: return "build_mismatch"; case R::invalid_packet: return "invalid_packet";
    case R::unexpected_message: return "unexpected_message"; case R::handshake_timeout: return "handshake_timeout";
    case R::idle_timeout: return "idle_timeout"; case R::send_timeout: return "send_timeout";
    case R::close_timeout: return "close_timeout"; case R::local_close: return "local_close";
    case R::peer_eof: return "peer_eof"; case R::transport_error: return "transport_error";
    }
    return "unknown";
}
std::string_view transport_name(cpp_network::CloseReason reason) {
    using R = cpp_network::CloseReason;
    switch (reason) {
    case R::local: return "local"; case R::peer: return "peer"; case R::io_error: return "io_error";
    case R::callback_error: return "callback_error"; case R::drained: return "drained";
    case R::drain_timeout: return "drain_timeout";
    }
    return "unknown";
}
} // namespace

std::size_t socket_session_buffer_reservation(const SocketConfig& config) {
    const auto one_frame = session::packet_capacity(config.session) + transport::length_prefix_bytes;
    if (!config.transport.receive_chunk || !config.transport.send_messages ||
        config.receive_buffer_bytes < one_frame ||
        config.transport.receive_chunk > config.receive_buffer_bytes - one_frame ||
        config.transport.send_bytes < one_frame || !config.frames_per_turn ||
        config.processing_budget <= std::chrono::microseconds::zero())
        throw std::invalid_argument("invalid socket session bounds");
    // Session에 있는 기한 검증도 같은 경로로 수행한다. 소켓이나 타이머는 생성하지 않는다.
    const session::Session validated(config.session, protocol::SessionId{1}, 1, session::Clock::now());
    std::size_t bytes = 0;
    for (const auto part : {config.transport.send_bytes, config.receive_buffer_bytes,
                           config.transport.receive_chunk, session::packet_capacity(config.session), one_frame}) {
        if (part > std::numeric_limits<std::size_t>::max() - bytes)
            throw std::invalid_argument("socket session buffer reservation overflow");
        bytes += part;
    }
    return bytes;
}

struct SocketSession::Impl : std::enable_shared_from_this<Impl> {
    SerialExecutor serial;
    const SocketConfig config;
    const protocol::SessionId id;
    session::Session core;
    transport::FrameAssembler frames;
    asio::steady_timer timer;
    std::unique_ptr<cpp_network::Connection> connection;
    OnClosed on_closed;
    SocketStats stats;
    std::vector<std::byte> output;
    std::atomic<bool> start_requested{false};
    std::atomic<bool> close_requested{false};
    bool finished = false;
    bool drive_posted = false;
    bool timer_waiting = false;
    bool timer_cancel_requested = false;
    bool drain_requested = false;
    bool handshake_reported = false;

    Impl(SerialExecutor executor, SocketConfig settings, protocol::SessionId id,
         std::uint64_t generation, OnClosed closed)
        : serial(std::move(executor)), config(settings), id(id),
          core(config.session, id, generation, session::Clock::now()),
          frames(session::packet_capacity(config.session), config.receive_buffer_bytes),
          timer(serial), on_closed(std::move(closed)) {
        const auto one_frame = session::packet_capacity(config.session) + transport::length_prefix_bytes;
        (void)socket_session_buffer_reservation(config);
        if (!on_closed) throw std::invalid_argument("socket session close callback required");
        output.reserve(one_frame);
    }

    void emit(std::string_view event, log::Level level = log::Level::info,
              std::string_view transport = {}, std::error_code error = {}) {
        if (!config.logger) return;
        log::Record record;
        record.level = level; record.event = log::Token(event);
        record.host_id = config.log_host_id; record.session_id = id.raw(); record.generation = core.generation();
        record.reason = log::Token(reason_name(core.reason())); record.transport_reason = log::Token(transport);
        record.error_code = error.value();
        if (error) record.error_category = log::Token(error.category().name());
        record.frames = stats.frames; record.received_bytes = stats.received_bytes;
        record.completed_send_bytes = stats.completed_send_bytes; record.send_blocks = stats.send_blocks;
        (void)config.logger->write(record);
    }
    void observe_handshake() {
        if (handshake_reported) return;
        if (core.state() == session::State::active) {
            handshake_reported = true; emit("handshake_accepted");
        } else if (core.state() == session::State::closing) {
            handshake_reported = true; emit("handshake_rejected", log::Level::warning);
        }
    }

    void attach(SessionSocket socket) {
        const auto weak = weak_from_this();
        connection = std::make_unique<cpp_network::Connection>(
            asio::ip::tcp::socket(std::move(socket)), config.transport, cpp_network::Callbacks{
            [weak](auto bytes) {
                if (auto self = weak.lock()) {
                    if (self->finished) return false;
                    self->stats.received_bytes += bytes.size();
                    if (!self->frames.push(bytes)) self->invalid_frame();
                    self->stats.peak_receive_bytes = std::max(self->stats.peak_receive_bytes, self->frames.buffered());
                    self->drive();
                }
                // 다음 읽기는 drive가 제한과 상태를 확인한 뒤 resume으로 허용한다.
                return false;
            },
            [weak](auto info) {
                if (auto self = weak.lock()) self->transport_closed(info);
            },
            [weak] { if (auto self = weak.lock()) self->drive(); },
            [weak](auto info) {
                if (auto self = weak.lock(); self && !self->finished && info.status == cpp_network::WriteStatus::written)
                    self->stats.completed_send_bytes += info.bytes;
            }});
    }

    void invalid_frame() {
        // 빈 패킷은 기존 세션의 invalid_packet 경로로 종료된다.
        (void)core.on_frame(core.generation(), {}, session::Clock::now());
    }

    bool send_output() {
        const auto pending = core.output();
        if (!pending) return true;
        output.clear();
        if (!transport::write_frame(output, pending->bytes, session::packet_capacity(config.session)))
            throw std::logic_error("session output exceeded frame contract");
        const auto result = connection->send(output);
        auto mapped = session::SendResult::failed;
        if (result == cpp_network::SendResult::accepted) {
            mapped = session::SendResult::accepted;
            stats.accepted_send_bytes += output.size();
            stats.peak_send_bytes = std::max(stats.peak_send_bytes, connection->pending().bytes);
        } else if (result == cpp_network::SendResult::would_block) {
            mapped = session::SendResult::would_block;
            ++stats.send_blocks;
        }
        core.on_send_result(pending->token, mapped, session::Clock::now());
        observe_handshake();
        return mapped != session::SendResult::would_block;
    }

    void schedule_drive() {
        if (drive_posted || finished) return;
        drive_posted = true;
        asio::post(serial, [self = shared_from_this()] {
            self->drive_posted = false;
            self->drive();
        });
    }

    void drive() {
        if (finished) return;
        if (close_requested) core.close(session::Clock::now());
        const auto begin = session::Clock::now();
        std::size_t processed = 0;
        while (core.state() != session::State::closed) {
            if (!send_output() || !core.can_receive()) break;
            if (processed >= config.frames_per_turn ||
                (processed && session::Clock::now() - begin >= config.processing_budget)) {
                if (frames.buffered()) { ++stats.budget_yields; schedule_drive(); }
                break;
            }
            std::span<const std::byte> frame;
            const auto result = frames.next_frame(frame);
            if (result == transport::FrameResult::incomplete) break;
            if (result == transport::FrameResult::too_large) { invalid_frame(); break; }
            ++stats.frames;
            ++processed;
            (void)core.on_frame(core.generation(), frame, session::Clock::now());
            observe_handshake();
        }
        if (core.state() == session::State::closed) connection->close();
        else if (core.close_mode() == session::CloseMode::drain) {
            if (!drain_requested) {
                drain_requested = true;
                connection->close_after_flush(core.timer()->deadline);
            }
        }
        else if (!drive_posted && core.can_receive() && frames.capacity() >= config.transport.receive_chunk)
            connection->resume();
        arm_timer();
    }

    void arm_timer() {
        const auto token = core.timer();
        if (finished) {
            if (timer_waiting && !timer_cancel_requested) {
                timer_cancel_requested = true;
                timer.cancel();
            }
            return;
        }
        // 종료 취소 완료까지 이 타이머의 핸들러가 상태 수명을 유지한다.
        // 실행 문맥이 파괴되어도 핸들러 해제로 정리되며 자기 소유 순환 참조는 없다.
        const auto due = token ? token->deadline : session::Time::max();
        if (timer_waiting) {
            // 기한 연장은 이전 타이머가 깨었을 때 반영한다. 취소 완료도 한 개만 대기한다.
            if (due < timer.expiry() && !timer_cancel_requested) {
                timer_cancel_requested = true;
                timer.cancel();
            }
            return;
        }
        timer.expires_at(due);
        timer_waiting = true;
        timer.async_wait([self = shared_from_this()](std::error_code error) {
            self->timer_waiting = false;
            self->timer_cancel_requested = false;
            if (self->finished) return;
            const auto current = self->core.timer();
            const auto now = session::Clock::now();
            if (!error && current && now >= current->deadline) self->core.on_timeout(*current, now);
            self->drive();
        });
    }

    void transport_closed(cpp_network::CloseInfo info) {
        if (finished) return;
        const auto now = session::Clock::now();
        if (info.reason == cpp_network::CloseReason::drained)
            core.on_transport_drained(core.generation(), now);
        const bool error = info.reason == cpp_network::CloseReason::io_error ||
                           info.reason == cpp_network::CloseReason::callback_error ||
                           info.reason == cpp_network::CloseReason::drain_timeout;
        if (info.reason == cpp_network::CloseReason::peer && core.can_receive() && frames.buffered())
            invalid_frame();
        core.on_transport_closed(core.generation(), error, session::Clock::now());
        finished = true;
        timer.cancel();
        const auto level = core.reason() == session::CloseReason::transport_error ? log::Level::error :
            core.reason() == session::CloseReason::local_close || core.reason() == session::CloseReason::peer_eof
                ? log::Level::info : log::Level::warning;
        emit("session_closed", level, transport_name(info.reason), info.error);
        const SocketResult result{core.reason(), stats};
        auto callback = std::move(on_closed);
        callback(result);
    }
};

SocketSession::SocketSession(SessionSocket socket, SocketConfig config, protocol::SessionId id,
                             std::uint64_t generation, OnClosed closed)
    : impl_(std::make_shared<Impl>(socket.get_executor(), config, id, generation, std::move(closed))) {
    impl_->attach(std::move(socket));
}
SocketSession::~SocketSession() { close(); }
void SocketSession::start() {
    if (impl_->start_requested.exchange(true)) return;
    asio::post(impl_->serial, [self = impl_] {
        if (self->finished) return;
        self->emit("connection_accepted");
        self->connection->start();
        self->drive();
    });
}
void SocketSession::close() {
    if (impl_->close_requested.exchange(true)) return;
    asio::post(impl_->serial, [self = impl_] { self->drive(); });
}

} // mo::net 네임스페이스 끝

// drain: 송신 대기열과 진행 중 쓰기가 비워지기를 기다리는 처리. 원격 수신 확인은 아니다.
// resume: 중단한 읽기를 다시 허용하는 처리. weak: 소유권을 늘리지 않는 약한 참조.

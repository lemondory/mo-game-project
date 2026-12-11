#include "socket_host.hpp"
#include "framing.hpp"
#include "log_test_support.hpp"
#include <asio.hpp>
#include <array>
#include <atomic>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace n = mo::net;
namespace p = mo::protocol;
namespace s = mo::session;
namespace t = mo::transport;
using asio::ip::tcp;
using namespace std::chrono_literals;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

template<class T> std::vector<std::byte> wire(const T& message) {
    std::array<std::byte, p::max_control_packet_bytes> bytes{};
    p::Writer writer(bytes);
    check(p::encode_packet(writer, message), "encode");
    std::vector<std::byte> result;
    check(t::write_frame(result, writer.view(), p::max_control_packet_bytes), "frame");
    return result;
}

struct Peer {
    tcp::socket socket;
    t::FrameAssembler frames{p::max_control_packet_bytes, 4096};
    std::vector<p::Packet> packets;
    bool closed = false;
    Peer(asio::io_context& io, tcp::endpoint address) : socket(io) { socket.connect(address); }
    void send(std::span<const std::byte> bytes) {
        asio::write(socket, asio::buffer(bytes.data(), bytes.size()));
    }
    void handshake(std::uint32_t build = 1) { send(wire(p::Handshake{p::wire_version, 0, build})); }
    void poll() {
        if (closed || !socket.is_open()) return;
        socket.non_blocking(true);
        for (;;) {
            std::array<std::byte, 1024> bytes{};
            std::error_code error;
            const auto size = socket.read_some(asio::buffer(bytes), error);
            if (size) {
                check(frames.push(std::span(bytes).first(size)), "peer buffer overflow");
                std::span<const std::byte> frame;
                while (frames.next_frame(frame) == t::FrameResult::frame) {
                    const auto decoded = p::decode_packet(frame);
                    check(decoded.has_value(), "invalid response");
                    packets.push_back(*decoded);
                }
            }
            if (error == asio::error::would_block || error == asio::error::try_again) break;
            if (error == asio::error::eof || error == asio::error::connection_reset) { closed = true; break; }
            if (error) throw std::system_error(error);
        }
        socket.non_blocking(false);
    }
    p::SessionId id() const { return std::get<p::HandshakeAck>(packets.at(0)).session; }
};

struct Fixture {
    asio::io_context io;
    asio::io_context clients;
    std::unique_ptr<n::SocketHost> host;
    std::vector<std::unique_ptr<Peer>> peers;
    std::vector<std::pair<p::SessionId, n::SocketResult>> retired;
    std::optional<n::HostResult> result;
    unsigned notifications = 0;
    bool throw_on_retire = false;

    explicit Fixture(n::HostConfig config = {}) {
        host = std::make_unique<n::SocketHost>(io.get_executor(), tcp::endpoint{tcp::v4(), 0}, config,
            n::HostCallbacks{
                [this](auto id, auto value) {
                    retired.emplace_back(id, value);
                    if (throw_on_retire) throw std::runtime_error("application callback");
                },
                [this](auto value) { result = value; ++notifications; }});
    }
    Peer& connect() {
        auto address = host->local_endpoint();
        address.address(asio::ip::address_v4::loopback());
        peers.push_back(std::make_unique<Peer>(clients, address));
        return *peers.back();
    }
    void step() {
        if (io.stopped()) io.restart();
        io.run_for(1ms);
        for (auto& peer : peers) peer->poll();
    }
    template<class Predicate> void until(Predicate done) {
        const auto deadline = s::Clock::now() + 5s;
        while (!done() && s::Clock::now() < deadline) step();
        check(done(), "host test deadline");
    }
    void settle() { for (int i = 0; i < 20; ++i) step(); }
    void finish() {
        host->close();
        until([&] { return result.has_value(); });
        io.restart();
        io.run(); // 취소한 lifetime/session 타이머까지 모두 회수한다.
        check(notifications == 1, "duplicate host close");
        check(result->stats.accepted == result->stats.closed &&
              result->stats.active == 0 && result->stats.reserved_buffer_bytes == 0, "leaked host reservation");
        check(retired.size() == result->stats.closed, "missing session close");
    }
};

void exchange() {
    Fixture f;
    f.host->start();
    for (int i = 0; i < 8; ++i) f.connect().handshake();
    f.until([&] { for (auto& peer : f.peers) if (peer->packets.empty()) return false; return true; });
    std::set<p::SessionId> ids;
    for (std::size_t i = 0; i < f.peers.size(); ++i) {
        check(f.peers[i]->id().valid(), "invalid session id");
        check(ids.insert(f.peers[i]->id()).second, "duplicate session id");
        f.peers[i]->send(wire(p::Ping{100 + i}));
    }
    f.until([&] { for (auto& peer : f.peers) if (peer->packets.size() != 2) return false; return true; });
    for (std::size_t i = 0; i < f.peers.size(); ++i)
        check(std::get<p::Pong>(f.peers[i]->packets[1]).echoed_sent_at_us == 100 + i, "crossed session response");
    check(f.host->stats().active == 8, "missing registered sessions");
    f.finish();
}

void limits(bool budget) {
    n::HostConfig config;
    const auto reservation = n::socket_session_buffer_reservation(config.socket);
    config.max_connections = budget ? 20 : 2;
    config.max_buffer_bytes = reservation * (budget ? 2 : 20) + (budget ? reservation - 1 : 0);
    Fixture f(config);
    f.host->start();
    auto& first = f.connect(); first.handshake();
    auto& second = f.connect(); second.handshake();
    f.until([&] { return !first.packets.empty() && !second.packets.empty(); });
    auto& waiting = f.connect(); waiting.handshake();
    f.settle();
    const auto full = f.host->stats();
    check(full.active == 2 && full.accepted == 2 && waiting.packets.empty(), "admission limit exceeded");
    check(full.reserved_buffer_bytes == 2 * reservation && full.accept_pauses == 1, "reservation/pausing mismatch");
    const auto old_id = first.id();
    first.socket.close();
    f.until([&] { return !waiting.packets.empty(); });
    check(waiting.id() != old_id && waiting.id() != second.id(), "retired session id reused");
    check(f.retired.size() == 1 && f.retired[0].first == old_id, "wrong session removed");
    second.send(wire(p::Ping{900}));
    f.until([&] { return second.packets.size() == 2; });
    check(std::get<p::Pong>(second.packets[1]).echoed_sent_at_us == 900, "remaining connection disrupted");
    f.finish();
    check(f.result->stats.peak_active == 2 && f.result->stats.peak_reserved_buffer_bytes == 2 * reservation,
          "aggregate peak exceeded");
}

void release_paths() {
    n::HostConfig config;
    config.max_connections = 1;
    config.socket.session.handshake_timeout = 50ms;
    Fixture f(config);
    f.host->start();
    f.connect(); // handshake 미전송은 slot을 영구 점유하지 않는다.
    f.until([&] { return f.retired.size() == 1; });
    check(f.retired[0].second.reason == s::CloseReason::handshake_timeout, "handshake slot leaked");
    auto& rejected = f.connect(); rejected.handshake(99);
    f.until([&] { return f.retired.size() == 2 && rejected.closed; });
    check(f.retired[1].second.reason == s::CloseReason::build_mismatch && rejected.packets.size() == 1,
          "rejection did not drain/release");
    auto& invalid = f.connect(); invalid.send(wire(p::Ping{1}));
    f.until([&] { return f.retired.size() == 3; });
    check(f.retired[2].second.reason == s::CloseReason::unexpected_message, "invalid peer slot leaked");
    auto& healthy = f.connect(); healthy.handshake();
    f.until([&] { return !healthy.packets.empty(); });
    f.finish();
    check(f.result->stats.accepted == 4 && f.result->stats.peak_active == 1, "release count/bound");
}

void shutdown() {
    n::HostConfig config;
    config.max_connections = 3;
    Fixture f(config);
    f.host->start();
    f.connect().handshake();
    f.connect();
    auto& partial = f.connect();
    const std::array<std::byte, 1> fragment{std::byte{18}};
    partial.send(fragment);
    f.until([&] { return f.host->stats().active == 3; });
    f.connect().handshake(); // backlog에서 기다리는 연결도 종료를 막지 않는다.
    f.host->close(); f.host->close(); f.host->start();
    f.finish();
    check(f.result->reason == n::HostCloseReason::local && f.result->stats.accepted == 3, "shutdown accepted extra peer");
    for (const auto& [id, result] : f.retired) {
        (void)id;
        check(result.reason == s::CloseReason::local_close, "shutdown reason");
    }
}

void lifecycle() {
    { Fixture f; f.host->close(); f.host->start(); f.finish(); check(f.result->stats.accepted == 0, "start after close"); }
    { Fixture f; f.host->start(); f.step(); f.finish(); check(f.result->stats.accepted == 0, "pending accept cancellation"); }
    { Fixture f; f.host.reset(); f.until([&] { return f.result.has_value(); }); check(f.notifications == 1, "destructor notification"); }
    {
        Fixture f;
        f.host->start();
        auto& peer = f.connect(); peer.handshake();
        f.until([&] { return !peer.packets.empty(); });
        f.host.reset();
        f.until([&] { return f.result.has_value(); });
        check(f.notifications == 1 && f.retired.size() == 1, "active destructor leaked sessions");
    }
    // io_context를 더 실행하지 않고 파괴해도 host와 콜백 사이에 참조 순환이 없어야 한다.
    std::weak_ptr<int> weak;
    {
        asio::io_context io;
        auto marker = std::make_shared<int>(1);
        weak = marker;
        n::SocketHost host(io.get_executor(), {tcp::v4(), 0}, {}, {{}, [marker](auto) {}});
        host.start();
        io.poll();
        io.stop();
    }
    check(weak.expired(), "stopped context leaked host");
}

void callbacks() {
    Fixture f;
    f.throw_on_retire = true;
    f.host->start();
    auto& peer = f.connect(); peer.handshake();
    auto& other = f.connect(); other.handshake();
    f.until([&] { return !peer.packets.empty() && !other.packets.empty(); });
    peer.socket.close();
    f.until([&] { return f.result.has_value(); });
    check(f.result->reason == n::HostCloseReason::callback_error, "callback exception not contained");
    f.finish();
}

void invalid_config() {
    asio::io_context io;
    const auto rejects = [&](n::HostConfig config, bool callback = true) {
        bool rejected = false;
        try {
            n::HostCallbacks callbacks;
            if (callback) callbacks.on_closed = [](auto) {};
            n::SocketHost host(io.get_executor(), {tcp::v4(), 0}, config, std::move(callbacks));
        } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "invalid config accepted");
    };
    n::HostConfig c; c.max_connections = 0; rejects(c);
    c = {}; c.max_buffer_bytes = n::socket_session_buffer_reservation(c.socket) - 1; rejects(c);
    c = {}; c.socket.transport.send_bytes = std::numeric_limits<std::size_t>::max(); rejects(c);
    c = {}; c.socket.receive_buffer_bytes = 0; rejects(c);
    c = {}; c.socket.transport.receive_chunk = 0; rejects(c);
    c = {}; c.socket.transport.send_messages = 0; rejects(c);
    c = {}; c.socket.session.handshake_timeout = 0ms; rejects(c);
    c = {}; c.socket.frames_per_turn = 0; rejects(c);
    c = {}; c.socket.processing_budget = 0us; rejects(c);
    c = {}; c.listener.backlog = 0; rejects(c);
    rejects({}, false);
}

void multithread() {
    asio::io_context io;
    asio::io_context clients;
    auto guard = asio::make_work_guard(io);
    std::atomic<unsigned> closes{0};
    std::atomic<unsigned> retired{0};
    std::atomic<bool> broken{false};
    n::HostConfig config;
    config.max_connections = 4;
    n::SocketHost host(io.get_executor(), {asio::ip::address_v4::loopback(), 0}, config,
        {[&](auto, auto) { ++retired; }, [&](auto result) {
            if (result.stats.active || result.stats.reserved_buffer_bytes || result.stats.accepted != result.stats.closed)
                broken = true;
            ++closes;
        }});
    std::vector<std::jthread> workers;
    for (int i = 0; i < 4; ++i) workers.emplace_back([&] { io.run(); });
    // 실패 예외에서도 실행 중 worker를 먼저 멈추고 join한다.
    struct Stop { asio::io_context& io; ~Stop() { io.stop(); } } stop{io};
    host.start();
    std::vector<std::unique_ptr<Peer>> peers;
    for (int i = 0; i < 4; ++i) {
        peers.push_back(std::make_unique<Peer>(clients, host.local_endpoint()));
        peers.back()->handshake();
    }
    const auto deadline = s::Clock::now() + 5s;
    while (host.stats().active != 4 && s::Clock::now() < deadline) std::this_thread::yield();
    check(host.stats().active == 4, "parallel admission");
    std::vector<std::jthread> callers;
    for (int i = 0; i < 4; ++i) callers.emplace_back([&] {
        for (int j = 0; j < 50; ++j) {
            host.start(); host.close();
            const auto stats = host.stats();
            if (stats.active > 4 || stats.closed > stats.accepted) broken = true;
        }
    });
    callers.clear();
    guard.reset();
    workers.clear(); // 모든 취소 완료 후 io.run이 자연스럽게 반환해야 한다.
    check(closes == 1 && retired == 4 && !broken, "parallel shutdown/accounting");
}

void churn() {
    asio::io_context io;
    asio::io_context clients;
    auto guard = asio::make_work_guard(io);
    std::atomic<unsigned> closed{0};
    n::HostConfig config;
    config.max_connections = 2;
    const auto reservation = n::socket_session_buffer_reservation(config.socket);
    config.max_buffer_bytes = 2 * reservation;
    n::SocketHost host(io.get_executor(), {asio::ip::address_v4::loopback(), 0}, config,
                      {{}, [&](auto) { ++closed; }});
    std::vector<std::jthread> workers;
    for (int i = 0; i < 4; ++i) workers.emplace_back([&] { io.run(); });
    struct Stop { asio::io_context& io; ~Stop() { io.stop(); } } stop{io};
    host.start();
    const auto until = [&](auto predicate) {
        const auto deadline = s::Clock::now() + 5s;
        while (!predicate() && s::Clock::now() < deadline) std::this_thread::yield();
        check(predicate(), "churn deadline");
    };
    Peer stable(clients, host.local_endpoint()); stable.handshake();
    until([&] { stable.poll(); return !stable.packets.empty(); });
    std::set<p::SessionId> ids{stable.id()};
    // 종료 통지가 host에 도착하기 전에 다음 접속을 시작해 retire/admit 교차를 만든다.
    for (std::uint64_t i = 0; i < 40; ++i) {
        Peer peer(clients, host.local_endpoint()); peer.handshake();
        until([&] { peer.poll(); return !peer.packets.empty(); });
        check(ids.insert(peer.id()).second, "churn reused id");
        stable.send(wire(p::Ping{i}));
        until([&] { stable.poll(); return stable.packets.size() == i + 2; });
        check(std::get<p::Pong>(stable.packets.back()).echoed_sent_at_us == i, "healthy peer starved");
        check(host.stats().peak_active <= 2 && host.stats().peak_reserved_buffer_bytes <= 2 * reservation,
              "churn exceeded admission budget");
        peer.socket.close();
    }
    stable.socket.close();
    until([&] { return host.stats().closed == 41; });
    host.close();
    guard.reset();
    workers.clear();
    check(closed == 1 && host.stats().active == 0 && host.stats().reserved_buffer_bytes == 0, "churn leaked slots");
}


void logging_events() {
    auto state = std::make_shared<log_test::State>();
    auto logger = std::make_shared<mo::log::Logger>(mo::log::Config{128}, std::make_unique<log_test::GateSink>(state));
    log_test::Release release{state};
    check(log_test::prime(*logger, *state), "log gate not entered");
    n::HostConfig config; config.socket.logger = logger; config.socket.session.handshake_timeout = 100ms;
    Fixture f(config); f.host->start();
    auto& good = f.connect(); good.handshake();
    f.until([&] { return good.packets.size() == 1; });
    for (int i = 0; i < 3; ++i) good.send(wire(p::Ping{static_cast<std::uint64_t>(i)}));
    f.until([&] { return good.packets.size() == 4; });
    auto& bad = f.connect(); bad.handshake(99);
    f.until([&] { return bad.closed; });
    auto& invalid = f.connect();
    const std::array<std::byte, 5> malformed{std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{255}};
    invalid.send(malformed); f.until([&] { return invalid.closed; });
    auto& silent = f.connect(); f.until([&] { return silent.closed; });
    f.finish();
    // 다른 호스트도 같은 logger를 사용한다. host_id는 프로세스 내에서 겹치지 않는다.
    Fixture other(config); other.host->start(); other.step(); other.finish();
    state->open(); logger->close();
    const auto stats = logger->stats();
    check(stats.accepted == stats.written && !stats.dropped_full && !stats.dropped_closed, "unexpected log loss");
    unsigned accepted = 0, rejected = 0, closed = 0, invalids = 0, timeouts = 0, hosts = 0;
    std::set<std::string> host_ids;
    for (const auto& line : state->lines) {
        const auto contains = [&](std::string_view text) { return line.find(text) != std::string::npos; };
        if (contains("\"event\":\"handshake_accepted\"")) {
            ++accepted; check(contains("\"session_id\":1,") && contains("\"generation\":1,"), "session correlation");
        }
        if (contains("\"event\":\"handshake_rejected\"")) {
            ++rejected; check(contains("\"reason\":\"build_mismatch\""), "rejection reason");
        }
        if (contains("\"event\":\"session_closed\"")) {
            ++closed;
            invalids += contains("\"reason\":\"invalid_packet\"") ? 1 : 0;
            timeouts += contains("\"reason\":\"handshake_timeout\"") ? 1 : 0;
            if (contains("\"session_id\":1,")) check(contains("\"frames\":4,"), "close aggregation");
        }
        if (contains("\"event\":\"host_closed\"")) {
            ++hosts; check(contains("\"active\":0,") && contains("\"reserved_buffer_bytes\":0,"), "close before cleanup");
            const auto start = line.find("\"host_id\":");
            host_ids.insert(line.substr(start, line.find(',', start) - start));
        }
        check(!contains("client_nonce") && !contains("payload"), "packet content logged");
    }
    check(accepted == 1 && rejected == 1 && closed == 4 && invalids == 1 && timeouts == 1 && hosts == 2 && host_ids.size() == 2,
          "missing/duplicate lifecycle log");
    check(state->lines.size() == 1 + 6 + 4 * 2 + 2, "per-packet log amplification");
}
void logging_pressure() {
    auto state = std::make_shared<log_test::State>();
    auto logger = std::make_shared<mo::log::Logger>(mo::log::Config{1}, std::make_unique<log_test::GateSink>(state));
    log_test::Release release{state};
    check(log_test::prime(*logger, *state), "log gate not entered");
    n::HostConfig config; config.socket.logger = logger;
    Fixture f(config); f.host->start();
    auto& peer = f.connect(); peer.handshake();
    f.until([&] { return peer.packets.size() == 1; });
    for (std::uint64_t i = 0; i < 32; ++i) peer.send(wire(p::Ping{i}));
    f.until([&] { return peer.packets.size() == 33; });
    f.finish();
    check(logger->stats().dropped_full > 0 && logger->stats().peak_queued == 1,
          "slow sink did not exercise bounded loss");
    state->open(); logger->close();
    check(logger->stats().accepted == logger->stats().written, "accepted logs lost at shutdown");
    // 이미 닫힌 logger를 주입해도 세션은 정상 처리되어야 한다.
    Fixture closed(config); closed.host->start(); auto& next = closed.connect(); next.handshake();
    closed.until([&] { return next.packets.size() == 1; }); closed.finish();
    check(logger->stats().dropped_closed > 0, "closed logger loss not counted");
}

void logging_failure() {
    struct FailedSink final : mo::log::Sink {
        bool write(std::string_view) override { throw std::runtime_error("disk unavailable"); }
        bool flush() override { return false; }
    };
    auto logger = std::make_shared<mo::log::Logger>(mo::log::Config{128}, std::make_unique<FailedSink>());
    n::HostConfig config; config.socket.logger = logger;
    Fixture f(config); f.host->start(); auto& peer = f.connect(); peer.handshake();
    f.until([&] { return peer.packets.size() == 1; });
    peer.send(wire(p::Ping{42})); f.until([&] { return peer.packets.size() == 2; });
    f.finish(); logger->close();
    const auto stats = logger->stats();
    check(stats.accepted > 0 && stats.write_failed == stats.accepted && stats.written == 0 && stats.flush_failed == 1,
          "failed sink affected networking or hid errors");
}
} // 익명 네임스페이스 끝

int main(int argc, char** argv) {
    try {
        const std::string name = argc > 1 ? argv[1] : "";
        if (name == "exchange") exchange();
        else if (name == "connection_limit") limits(false);
        else if (name == "buffer_limit") limits(true);
        else if (name == "release") release_paths();
        else if (name == "shutdown") shutdown();
        else if (name == "lifecycle") lifecycle();
        else if (name == "callbacks") callbacks();
        else if (name == "invalid_config") invalid_config();
        else if (name == "multithread") multithread();
        else if (name == "logging_failure") logging_failure();
        else if (name == "logging_events") logging_events();
        else if (name == "logging_pressure") logging_pressure();
        else if (name == "churn") churn();
        else throw std::runtime_error("unknown case");
        std::cout << "PASS " << name << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

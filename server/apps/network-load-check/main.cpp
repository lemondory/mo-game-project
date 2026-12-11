#include "socket_host.hpp"
#include "framing.hpp"
#include "latency_histogram.hpp"
#include <asio.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace n = mo::net;
namespace p = mo::protocol;
namespace t = mo::transport;
using asio::ip::tcp;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
struct Options {
    std::string scenario = "soak";
    int duration_ms = 1000;
    int connections = 8;
    int workers = 4;
    int snapshot_entities = 0;
    std::string json_path;
    std::string log_path;
};
int number(const std::string& value) {
    int result{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    require(error == std::errc{} && end == value.data() + value.size(), "invalid integer option");
    return result;
}
Options options(int argc, char** argv) {
    Options value;
    for (int i = 1; i < argc; i += 2) {
        require(i + 1 < argc, "each option requires a value");
        const std::string key = argv[i], argument = argv[i + 1];
        if (key == "--scenario") value.scenario = argument;
        else if (key == "--duration-ms") value.duration_ms = number(argument);
        else if (key == "--connections") value.connections = number(argument);
        else if (key == "--workers") value.workers = number(argument);
        else if (key == "--snapshot-entities") value.snapshot_entities = number(argument);
        else if (key == "--log-file") value.log_path = argument;
        else if (key == "--json") value.json_path = argument;
        else throw std::runtime_error("unknown option: " + key);
    }
    require(value.scenario == "isolation" || value.scenario == "burst" ||
            value.scenario == "churn" || value.scenario == "soak", "unknown scenario");
    require(value.duration_ms >= 500 && value.duration_ms <= 600000, "duration must be 500..600000 ms");
    require(value.connections >= 4 && value.connections <= 256, "connections must be 4..256");
    require(value.workers >= 1 && value.workers <= 16, "workers must be 1..16");
    require(value.snapshot_entities >= 0 && value.snapshot_entities <= 256, "snapshot entities must be 0..256");
    return value;
}
template<class T> std::vector<std::byte> wire(const T& message) {
    std::array<std::byte, p::max_control_packet_bytes> bytes{};
    p::Writer writer(bytes);
    std::vector<std::byte> result;
    require(p::encode_packet(writer, message) && t::write_frame(result, writer.view(), p::max_control_packet_bytes),
            "encode failed");
    return result;
}

enum class Kind { healthy, slow, idle, transient };
struct Totals {
    std::uint64_t scheduled{}, skipped{}, sent{}, responses{}, cancelled{}, slow_bytes{}, rotations{};
    std::uint64_t connects_started{}, connects_completed{}, handshakes{};
    std::size_t snapshot_packet_bytes{};
    mo::Histogram latency;
    // 접속 시작 → 연결 완료, 연결 완료 → 승인 ACK 수신. 운영체제별 접속 비용을 구분해 보기 위한 값이다.
    mo::Histogram connect_latency, handshake_latency;
};
std::string latency_summary(const char* name, const mo::Histogram& histogram) {
    return std::string(name) + " p50/p99/max us=" + std::to_string(histogram.percentile_us(50)) + "/" +
           std::to_string(histogram.percentile_us(99)) + "/" + std::to_string(histogram.max_us());
}
std::string connection_summary(const Totals& totals) {
    return "connects started/completed/ready=" + std::to_string(totals.connects_started) + "/" +
           std::to_string(totals.connects_completed) + "/" + std::to_string(totals.handshakes) + ", " +
           latency_summary("connect", totals.connect_latency) + ", " +
           latency_summary("handshake", totals.handshake_latency);
}

// 부하 생성기는 하나의 스레드에서 실행한다. 소켓·출력·미응답 요청 모두 유한하다.
// 응답과 독립적인 10ms 간격으로 정상 입력을 시도하며 밀린 입력은 skipped에 기록한다.
struct Peer : std::enable_shared_from_this<Peer> {
    tcp::socket socket;
    Kind kind;
    Totals& totals;
    const std::uint32_t snapshot_entities;
    t::FrameAssembler frames;
    std::vector<std::byte> output;
    std::size_t offset{};
    struct Request { std::uint64_t token; Clock::time_point due; };
    std::deque<Request> pending;
    Clock::time_point started_at = Clock::now(), connected_at{}, next{};
    bool connected = false, ready = false, done = false;
    p::SessionId id;
    std::uint64_t sequence{}, responses{};

    Peer(asio::io_context& io, Kind type, Totals& counters, int entities)
        : socket(io), kind(type), totals(counters), snapshot_entities(static_cast<std::uint32_t>(entities)),
          frames(entities ? p::max_snapshot_packet_bytes : p::max_control_packet_bytes, 32768) {}
    std::vector<std::byte> request(std::uint64_t token) const {
        return snapshot_entities ? wire(p::SnapshotProbe{token, snapshot_entities}) : wire(p::Ping{token});
    }
    void response(std::uint64_t token) {
        require(ready && !pending.empty() && token == pending.front().token, "lost, duplicate or reordered response");
        totals.latency.record(Clock::now() - pending.front().due);
        pending.pop_front(); ++responses; ++totals.responses;
    }
    void connect(tcp::endpoint endpoint) {
        socket.open(tcp::v4());
        socket.set_option(tcp::no_delay(true));
        if (kind == Kind::slow) socket.set_option(asio::socket_base::receive_buffer_size(1024));
        ++totals.connects_started;
        socket.async_connect(endpoint, [self = shared_from_this()](std::error_code error) {
            if (self->done) return;
            if (error) throw std::system_error(error, "load client connect");
            self->connected = true;
            self->connected_at = Clock::now();
            ++self->totals.connects_completed;
            self->totals.connect_latency.record(self->connected_at - self->started_at);
            self->socket.non_blocking(true);
            if (self->kind != Kind::idle) self->output = wire(p::Handshake{p::wire_version, 0, 1});
        });
    }
    void close() {
        if (done) return;
        done = true;
        totals.cancelled += pending.size();
        pending.clear();
        std::error_code ignored;
        socket.close(ignored);
    }
    void flush() {
        if (offset == output.size()) return;
        std::error_code error;
        const auto bytes = socket.write_some(asio::buffer(output.data() + offset, output.size() - offset), error);
        offset += bytes;
        if (kind == Kind::slow && ready) totals.slow_bytes += bytes;
        if (error != asio::error::would_block && error != asio::error::try_again && error)
            throw std::system_error(error, "load client write");
        if (offset == output.size()) { output.clear(); offset = 0; }
    }
    void receive() {
        if (kind == Kind::idle || (kind == Kind::slow && ready)) return;
        // 한 연결이 부하 생성기의 한 차례를 독점하지 않도록 읽기 횟수도 제한한다.
        for (int turn = 0; turn < 4; ++turn) {
            std::array<std::byte, 1024> bytes{};
            std::error_code error;
            const auto size = socket.read_some(asio::buffer(bytes), error);
            if (size) {
                require(frames.push(std::span(bytes).first(size)), "client framing bound exceeded");
                std::span<const std::byte> frame;
                while (frames.next_frame(frame) == t::FrameResult::frame) {
                    const auto packet = p::decode_packet(frame);
                    require(packet.has_value(), "invalid server response");
                    if (const auto* ack = std::get_if<p::HandshakeAck>(&*packet)) {
                        require(!ready && ack->status == p::HandshakeStatus::accepted && ack->session.valid(), "invalid handshake ACK");
                        ready = true; id = ack->session; next = Clock::now();
                        ++totals.handshakes;
                        totals.handshake_latency.record(next - connected_at);
                    } else if (const auto* pong = std::get_if<p::Pong>(&*packet)) {
                        require(!snapshot_entities, "Pong received in snapshot mode");
                        response(pong->echoed_sent_at_us);
                    } else if (const auto* snapshot = std::get_if<p::StateSnapshot>(&*packet)) {
                        require(snapshot_entities && snapshot->entities.size() == snapshot_entities &&
                                snapshot->server_tick == snapshot->processed_input_seq, "invalid snapshot metadata");
                        for (std::size_t i = 0; i < snapshot->entities.size(); ++i) {
                            const auto coordinate = static_cast<std::int32_t>(i);
                            const p::EntityState expected{p::EntityId{i + 1}, coordinate * 100 - 10000,
                                -coordinate * 50, coordinate % 3 * 10, 100, p::ActorState::idle};
                            require(snapshot->entities[i] == expected, "snapshot content mismatch");
                        }
                        totals.snapshot_packet_bytes = std::max(totals.snapshot_packet_bytes, frame.size());
                        response(snapshot->processed_input_seq);
                    } else throw std::runtime_error("unexpected server message");
                }
            }
            if (error == asio::error::would_block || error == asio::error::try_again) return;
            if (error) throw std::system_error(error, "unexpected peer closure");
            if (kind == Kind::slow && ready) return;
        }
    }
    void step(bool generate) {
        if (done) return;
        require(ready || kind == Kind::idle || Clock::now() - started_at < 10s,
                std::string(connected ? "client handshake deadline after connect: " :
                                        "client handshake deadline before connect: ") + connection_summary(totals));
        if (!connected) return;
        flush(); receive();
        if (!ready || !generate) return;
        // 일시 연결은 첫 응답 뒤 새 요청을 만들지 않고 미응답 요청만 회수한 뒤 교체된다.
        // 한 차례가 요청 간격보다 길면(Windows의 1ms sleep은 약 15ms) 매 차례 새 요청이 생겨
        // 미응답이 0인 순간이 오지 않고 교체가 멈춘다.
        if (kind == Kind::transient && responses) return;
        if (kind == Kind::slow) {
            if (output.empty()) {
                const auto ping = request(1);
                for (int i = 0; i < 256; ++i) output.insert(output.end(), ping.begin(), ping.end());
            }
        } else if (Clock::now() >= next) {
            const auto now = Clock::now();
            const auto count = static_cast<std::uint64_t>((now - next) / 10ms) + 1;
            totals.scheduled += count;
            totals.skipped += count - 1;
            const auto due = next + 10ms * (count - 1);
            next += 10ms * count;
            if (!output.empty() || pending.size() == 128) ++totals.skipped;
            else {
                output = request(++sequence);
                pending.push_back({sequence, due});
                ++totals.sent;
            }
        }
        flush();
    }
};

struct Server {
    asio::io_context io;
    asio::executor_work_guard<asio::io_context::executor_type> guard{io.get_executor()};
    n::HostConfig config;
    std::mutex mutex;
    std::optional<n::HostResult> result;
    std::uint64_t notifications{}, frames{}, send_blocks{}, invalid_frames{};
    std::uint64_t slow_frames{}, slow_send_blocks{};
    std::vector<p::SessionId> slow_ids;
    bool bounds_ok = true;
    std::atomic<bool> failed{false};
    std::unique_ptr<n::SocketHost> host;
    std::vector<std::jthread> workers;

    explicit Server(const Options& options, std::shared_ptr<mo::log::Logger> logger) {
        config.socket.logger = std::move(logger);
        config.max_connections = static_cast<std::size_t>(options.connections);
        config.socket.session.enable_snapshot_probe = options.snapshot_entities != 0;
        if (options.snapshot_entities) config.socket.receive_buffer_bytes = 32768;
        config.socket.transport.send_bytes = mo::session::packet_capacity(config.socket.session) + t::length_prefix_bytes;
        config.socket.transport.send_messages = 1;
        config.socket.session.handshake_timeout = 10s;
        config.socket.session.idle_timeout = 2h;
        config.socket.session.send_timeout = 2h;
        config.max_buffer_bytes = n::socket_session_buffer_reservation(config.socket) * config.max_connections;
        config.listener.backlog = 512;
        host = std::make_unique<n::SocketHost>(io.get_executor(), tcp::endpoint{asio::ip::address_v4::loopback(), 0},
            config, n::HostCallbacks{
                [this](auto id, auto value) {
                    std::lock_guard lock(mutex);
                    frames += value.stats.frames;
                    send_blocks += value.stats.send_blocks;
                    invalid_frames += value.reason == mo::session::CloseReason::invalid_packet ? 1 : 0;
                    bounds_ok &= value.stats.peak_send_bytes <= config.socket.transport.send_bytes &&
                                 value.stats.peak_receive_bytes <= config.socket.receive_buffer_bytes;
                    for (auto slow : slow_ids) if (id == slow) {
                        slow_frames += value.stats.frames;
                        slow_send_blocks += value.stats.send_blocks;
                    }
                },
                [this](auto value) { std::lock_guard lock(mutex); result = value; ++notifications; }});
        host->start();
        try {
            for (int i = 0; i < options.workers; ++i) workers.emplace_back([this] {
                try { io.run(); } catch (...) { failed = true; }
            });
        } catch (...) {
            io.stop(); workers.clear(); throw;
        }
    }
    ~Server() { host->close(); io.stop(); workers.clear(); }
    bool closed() { std::lock_guard lock(mutex); return result.has_value(); }
    void check_bounds() {
        require(!failed, "server executor threw");
        const auto stats = host->stats();
        require(stats.active <= config.max_connections && stats.peak_active <= config.max_connections &&
                stats.reserved_buffer_bytes <= config.max_buffer_bytes &&
                stats.peak_reserved_buffer_bytes <= config.max_buffer_bytes, "host admission bound exceeded");
    }
    void finish() {
        host->close();
        const auto deadline = Clock::now() + 10s;
        while (!closed() && Clock::now() < deadline) { check_bounds(); std::this_thread::sleep_for(1ms); }
        require(closed(), "host shutdown deadline");
        guard.reset();
        workers.clear();
        require(notifications == 1 && result->reason == n::HostCloseReason::local &&
                result->stats.accepted == result->stats.closed && result->stats.active == 0 &&
                result->stats.reserved_buffer_bytes == 0 && bounds_ok, "host cleanup/accounting failed");
    }
};

std::string run(const Options& opt) {
    auto logger = opt.log_path.empty() ? nullptr :
        std::make_shared<mo::log::Logger>(mo::log::Config{}, mo::log::file_sink(opt.log_path));
    Server server(opt, logger);
    asio::io_context clients;
    Totals totals;
    using Group = std::vector<std::shared_ptr<Peer>>;
    Group healthy, load;
    const auto add = [&](Group& group, Kind kind) {
        auto peer = std::make_shared<Peer>(clients, kind, totals, opt.snapshot_entities);
        peer->connect(server.host->local_endpoint());
        group.push_back(peer);
    };
    const auto step = [&](bool generate = true) {
        if (clients.stopped()) clients.restart();
        clients.poll();
        for (auto& peer : healthy) peer->step(generate);
        for (auto& peer : load) peer->step(generate);
        server.check_bounds();
        std::this_thread::sleep_for(1ms);
    };
    const auto until = [&](auto predicate, bool generate = true) {
        const auto deadline = Clock::now() + 10s;
        while (!predicate() && Clock::now() < deadline) step(generate);
        require(predicate(), "load phase deadline");
    };
    const auto ready = [](const Group& group) {
        for (const auto& peer : group) if (!peer->ready) return false;
        return true;
    };
    const int stable_count = opt.scenario == "soak" ? opt.connections : opt.connections / 2;
    for (int i = 0; i < stable_count; ++i) add(healthy, Kind::healthy);
    until([&] { return ready(healthy); });
    if (opt.scenario == "isolation") {
        for (int i = stable_count; i < opt.connections; ++i) add(load, Kind::slow);
        until([&] { return ready(load); }, false);
        std::lock_guard lock(server.mutex);
        for (const auto& peer : load) server.slow_ids.push_back(peer->id);
    } else if (opt.scenario == "burst") {
        for (int i = stable_count; i < opt.connections; ++i) add(load, Kind::idle);
        until([&] { return server.host->stats().active == static_cast<std::size_t>(opt.connections); });
        // 더 많은 접속을 동시에 시작한다. client connect는 비동기이며 전체 기한이 있다.
        for (int i = 0; i < opt.connections * 2; ++i) add(load, Kind::transient);
    } else if (opt.scenario == "churn") {
        for (int i = stable_count; i < opt.connections; ++i) add(load, Kind::transient);
    }
    std::uint64_t pressure_responses = 0;
    std::vector<std::uint64_t> before_pressure;
    for (auto& peer : healthy) {
        pressure_responses += peer->responses;
        before_pressure.push_back(peer->responses);
    }
    const auto started = Clock::now();
    const auto end = started + std::chrono::milliseconds(opt.duration_ms);
    bool burst_released = false;
    std::uint64_t partial_closes = 0;
    while (Clock::now() < end) {
        step();
        if (opt.scenario == "burst" && !burst_released && Clock::now() - started >= 200ms) {
            require(server.host->stats().accepted == static_cast<std::uint64_t>(opt.connections), "burst bypassed admission limit");
            bool connected_in_backlog = false;
            for (auto& peer : load) if (peer->kind == Kind::transient) {
                require(!peer->ready, "backlogged peer received premature approval");
                connected_in_backlog |= peer->connected;
            }
            require(connected_in_backlog, "burst did not reach TCP backlog");
            for (auto& peer : load) if (peer->kind == Kind::idle) peer->close();
            burst_released = true;
        }
        for (auto& peer : load) {
            if (peer->kind != Kind::transient || peer->done || !peer->responses || !peer->pending.empty()) continue;
            // 절반은 불완전 프레임을 보내고 송신을 끝낸다. 실제 서버 종료 사유도 검사한다.
            if ((totals.rotations % 2) == 0) {
                const std::array<std::byte, 1> fragment{std::byte{18}};
                std::error_code error;
                const auto bytes = peer->socket.write_some(asio::buffer(fragment), error);
                if (!error && bytes == 1) {
                    peer->socket.shutdown(tcp::socket::shutdown_send, error);
                    if (!error) ++partial_closes;
                }
            }
            peer->close(); ++totals.rotations;
            if (opt.scenario != "burst") {
                auto next = std::make_shared<Peer>(clients, Kind::transient, totals, opt.snapshot_entities);
                next->connect(server.host->local_endpoint());
                peer = std::move(next);
            }
        }
    }
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    std::uint64_t healthy_responses = 0;
    for (std::size_t i = 0; i < healthy.size(); ++i) {
        require(healthy[i]->responses > before_pressure[i], "healthy client made no progress under pressure");
        healthy_responses += healthy[i]->responses;
    }
    require(healthy_responses > pressure_responses, "healthy clients stalled under pressure");
    if (opt.scenario == "burst") {
        require(burst_released, "burst release phase missing");
        // 최종 배치까지 handshake와 응답을 받고 닫는다.
        until([&] {
            bool all = true;
            for (auto& peer : load) if (!peer->done) {
                if (peer->responses && peer->pending.empty()) { peer->close(); ++totals.rotations; }
                else all = false;
            }
            return all;
        });
        require(totals.rotations == static_cast<std::uint64_t>(opt.connections * 2), "burst clients did not recover");
    } else if (opt.scenario == "churn") {
        require(totals.rotations >= static_cast<std::uint64_t>(opt.connections),
                "churn did not exercise reconnects: rotations=" + std::to_string(totals.rotations) + " in " +
                std::to_string(elapsed_ms) + " ms, " + connection_summary(totals));
    }
    // 정상 요청을 모두 회수한 뒤 종료해 누락 응답을 취소로 가리지 않는다.
    until([&] {
        for (auto& peer : healthy) if (!peer->pending.empty() || !peer->output.empty()) return false;
        for (auto& peer : load) if (peer->kind == Kind::transient && !peer->done &&
                                  (!peer->pending.empty() || !peer->output.empty() || !peer->ready)) return false;
        return true;
    }, false);
    for (auto& peer : healthy) peer->close();
    for (auto& peer : load) peer->close();
    if (clients.stopped()) clients.restart();
    clients.run();
    server.finish();
    if (logger) logger->close();
    const auto logs = logger ? logger->stats() : mo::log::Stats{};
    require(totals.scheduled == totals.sent + totals.skipped && totals.sent == totals.responses && totals.cancelled == 0,
            "request accounting mismatch");
    if (opt.scenario == "isolation")
        require(totals.slow_bytes > 0 && server.slow_frames > 1 && server.slow_send_blocks > 0,
                "slow reader traffic/backpressure not exercised");
    if (opt.scenario == "churn")
        require(partial_closes > 0 && server.invalid_frames > 0, "partial disconnect not observed");
    const auto& stats = server.result->stats;
    std::ostringstream json;
    json << "{\n  \"scenario\": \"" << opt.scenario << "\",\n  \"passed\": true,"
         << "\n  \"wire_version\": " << p::wire_version << ",\n  \"snapshot_entities\": " << opt.snapshot_entities << ","
         << "\n  \"snapshot_packet_bytes\": " << totals.snapshot_packet_bytes << ","
         << "\n  \"duration_ms\": " << elapsed_ms << ",\n  \"connections_limit\": " << opt.connections
         << ",\n  \"workers\": " << opt.workers << ",\n  \"accepted\": " << stats.accepted
         << ",\n  \"closed\": " << stats.closed << ",\n  \"peak_active\": " << stats.peak_active
         << ",\n  \"buffer_budget_bytes\": " << server.config.max_buffer_bytes
         << ",\n  \"peak_reserved_buffer_bytes\": " << stats.peak_reserved_buffer_bytes
         << ",\n  \"final_active\": " << stats.active << ",\n  \"final_reserved_buffer_bytes\": " << stats.reserved_buffer_bytes
         << ",\n  \"accept_pauses\": " << stats.accept_pauses << ",\n  \"scheduled\": " << totals.scheduled
         << ",\n  \"skipped\": " << totals.skipped << ",\n  \"sent\": " << totals.sent
         << ",\n  \"responses\": " << totals.responses << ",\n  \"healthy_responses_under_pressure\": " << healthy_responses - pressure_responses
         << ",\n  \"cancelled\": " << totals.cancelled << ",\n  \"rotations\": " << totals.rotations
         << ",\n  \"invalid_frame_closes\": " << server.invalid_frames
         << ",\n  \"slow_written_bytes\": " << totals.slow_bytes << ",\n  \"slow_server_frames\": " << server.slow_frames
         << ",\n  \"slow_send_blocks\": " << server.slow_send_blocks
         << ",\n  \"response_latency_p50_us\": " << totals.latency.percentile_us(50)
         << ",\n  \"response_latency_p99_us\": " << totals.latency.percentile_us(99)
         << ",\n  \"response_latency_max_us\": " << totals.latency.max_us()
         << ",\n  \"logs_accepted\": " << logs.accepted << ",\n  \"logs_written\": " << logs.written
         << ",\n  \"logs_dropped\": " << logs.dropped_full + logs.dropped_closed
         << ",\n  \"log_write_failures\": " << logs.write_failed << ",\n  \"log_flush_failures\": " << logs.flush_failed
         << ",\n  \"latency_overflows\": " << totals.latency.overflows()
         << ",\n  \"connects_started\": " << totals.connects_started
         << ",\n  \"connects_completed\": " << totals.connects_completed
         << ",\n  \"handshakes\": " << totals.handshakes
         << ",\n  \"connect_latency_p50_us\": " << totals.connect_latency.percentile_us(50)
         << ",\n  \"connect_latency_p99_us\": " << totals.connect_latency.percentile_us(99)
         << ",\n  \"connect_latency_max_us\": " << totals.connect_latency.max_us()
         << ",\n  \"handshake_latency_p50_us\": " << totals.handshake_latency.percentile_us(50)
         << ",\n  \"handshake_latency_p99_us\": " << totals.handshake_latency.percentile_us(99)
         << ",\n  \"handshake_latency_max_us\": " << totals.handshake_latency.max_us() << "\n}\n";
    return json.str();
}
} // 익명 네임스페이스 끝

int main(int argc, char** argv) {
    try {
        const auto config = options(argc, argv);
        const auto result = run(config);
        if (!config.json_path.empty()) {
            std::ofstream file(config.json_path);
            file << result;
            file.close();
            require(static_cast<bool>(file), "failed to write JSON report");
        }
        std::cout << result;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

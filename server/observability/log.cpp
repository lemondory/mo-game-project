#include "log.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace mo::log {
Token::Token(std::string_view value) noexcept {
    size = static_cast<std::uint8_t>(std::min(value.size(), bytes.size()));
    truncated = value.size() > bytes.size();
    for (std::size_t i = 0; i < size; ++i)
        bytes[i] = static_cast<unsigned char>(value[i]) < 128 ? value[i] : '?';
}
namespace {
Token make_run_id() {
    static std::atomic<std::uint64_t> next{1};
#ifdef _WIN32
    const auto process = _getpid();
#else
    const auto process = getpid();
#endif
    const auto started = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return Token(std::to_string(process) + "-" + std::to_string(started) + "-" + std::to_string(next.fetch_add(1)));
}
std::string_view name(Level level) {
    switch (level) {
    case Level::debug: return "debug"; case Level::info: return "info";
    case Level::warning: return "warning"; case Level::error: return "error";
    case Level::off: return "off";
    }
    return "unknown";
}
void quoted(std::string& out, std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (const unsigned char c : value) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 32 || c >= 127) {
            out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15];
        } else out += static_cast<char>(c);
    }
    out += '"';
}
class StreamSink final : public Sink {
    std::ostream& stream_;
public:
    explicit StreamSink(std::ostream& stream) : stream_(stream) {}
    bool write(std::string_view line) override {
        stream_.write(line.data(), static_cast<std::streamsize>(line.size()));
        return static_cast<bool>(stream_);
    }
    bool flush() override { stream_.flush(); return static_cast<bool>(stream_); }
};
class FileSink final : public Sink {
    std::ofstream stream_;
public:
    explicit FileSink(const std::filesystem::path& path) : stream_(path, std::ios::app | std::ios::binary) {
        if (!stream_) throw std::runtime_error("cannot open log file");
    }
    bool write(std::string_view line) override {
        stream_.write(line.data(), static_cast<std::streamsize>(line.size()));
        // worker에서 파일을 flush한다. fsync에 의한 영속화까지 보장하지 않는다.
        stream_.flush();
        return static_cast<bool>(stream_);
    }
    bool flush() override { stream_.flush(); return static_cast<bool>(stream_); }
};
} // namespace
std::unique_ptr<Sink> stream_sink(std::ostream& stream) { return std::make_unique<StreamSink>(stream); }
std::unique_ptr<Sink> file_sink(const std::filesystem::path& path) { return std::make_unique<FileSink>(path); }
std::string json_line(const Record& r) {
    std::string out;
    out.reserve(768);
    out = "{\"schema\":1,\"timestamp_us\":" + std::to_string(r.timestamp_us);
    const auto number = [&](std::string_view key, auto value) {
        out += ','; quoted(out, key); out += ':'; out += std::to_string(value);
    };
    const auto text = [&](std::string_view key, std::string_view value) {
        out += ','; quoted(out, key); out += ':'; quoted(out, value);
    };
    text("run_id", r.run_id.view()); number("sequence", r.sequence); text("level", name(r.level)); text("event", r.event.view());
    number("host_id", r.host_id); number("session_id", r.session_id); number("generation", r.generation);
    text("reason", r.reason.view()); text("transport_reason", r.transport_reason.view());
    number("error_code", r.error_code); text("error_category", r.error_category.view());
    number("frames", r.frames); number("received_bytes", r.received_bytes);
    number("completed_send_bytes", r.completed_send_bytes); number("send_blocks", r.send_blocks);
    number("accepted", r.accepted); number("closed", r.closed); number("accept_pauses", r.accept_pauses);
    number("active", r.active); number("reserved_buffer_bytes", r.reserved_buffer_bytes);
    out += ",\"truncated\":";
    out += r.run_id.truncated || r.event.truncated || r.reason.truncated || r.transport_reason.truncated || r.error_category.truncated
        ? "true" : "false";
    out += "}\n";
    return out;
}
struct Logger::Impl {
    const Config config;
    const Token run_id{make_run_id()};
    std::unique_ptr<Sink> sink;
    std::vector<Record> queue;
    std::mutex mutex, close_mutex;
    std::condition_variable ready;
    std::size_t head{}, count{};
    bool stopping{};
    std::atomic<bool> accepting{true};
    std::atomic<std::uint64_t> accepted{}, written{}, write_failed{}, flush_failed{};
    std::atomic<std::uint64_t> filtered{}, dropped_full{}, dropped_closed{};
    std::atomic<std::size_t> queued{}, peak_queued{};
    std::thread worker;
    Impl(Config settings, std::unique_ptr<Sink> output) : config(settings), sink(std::move(output)) {
        if (!sink || !config.queue_capacity || config.queue_capacity > 65536 ||
            config.minimum < Level::debug || config.minimum > Level::off)
            throw std::invalid_argument("logger needs sink, queue capacity 1..65536 and valid level");
        queue.resize(config.queue_capacity);
        worker = std::thread([this] { run(); });
    }
    void run() {
        for (;;) {
            Record record;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [this] { return count || stopping; });
                if (!count) break;
                record = queue[head]; head = (head + 1) % queue.size(); --count;
                queued.store(count);
            }
            try {
                if (sink->write(json_line(record))) ++written;
                else ++write_failed;
            } catch (...) { ++write_failed; }
        }
        try { if (!sink->flush()) ++flush_failed; } catch (...) { ++flush_failed; }
    }
    bool write(Record record) noexcept {
        if (!accepting.load()) { ++dropped_closed; return false; }
        if (record.level < config.minimum || record.level >= Level::off || record.level < Level::debug) {
            ++filtered; return false;
        }
        std::unique_lock lock(mutex);
        if (stopping) { ++dropped_closed; return false; }
        if (count == queue.size()) { ++dropped_full; return false; }
        record.run_id = run_id;
        record.timestamp_us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        record.sequence = ++accepted;
        queue[(head + count) % queue.size()] = record;
        queued.store(++count);
        peak_queued.store(std::max(peak_queued.load(), count));
        lock.unlock(); ready.notify_one();
        return true;
    }
    void close() {
        std::lock_guard close_lock(close_mutex);
        accepting.store(false);
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        if (worker.joinable()) worker.join();
    }
};
Logger::Logger(Config config, std::unique_ptr<Sink> sink) : impl_(std::make_unique<Impl>(config, std::move(sink))) {}
Logger::~Logger() { close(); }
bool Logger::write(Record record) noexcept { return impl_->write(record); }
void Logger::close() { impl_->close(); }
Stats Logger::stats() const noexcept {
    const auto& p = *impl_;
    return {p.accepted.load(), p.written.load(), p.write_failed.load(), p.flush_failed.load(),
            p.filtered.load(), p.dropped_full.load(), p.dropped_closed.load(),
            p.queued.load(), p.peak_queued.load()};
}
} // mo::log

#include "log.hpp"
#include "log_test_support.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <sstream>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace l = mo::log;
namespace {
void check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }
l::Record record(std::uint64_t id = 1) {
    l::Record r; r.event = l::Token("test_event"); r.session_id = id; return r;
}
void submit(l::Logger& logger, l::Record r = record()) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!logger.write(r)) {
        check(std::chrono::steady_clock::now() < end, "logger submit deadline");
        std::this_thread::yield();
    }
}
void encoding() {
    auto r = record(UINT64_MAX); r.event = l::Token("a\"\\\n\r\t");
    r.reason = l::Token(std::string(80, 'x')); r.error_code = -1;
    const auto json = l::json_line(r);
    check(json.find("\"event\":\"a\\\"\\\\\\u000a\\u000d\\u0009\"") != std::string::npos, "JSON escaping");
    check(json.find("18446744073709551615") != std::string::npos, "64 bit id lost");
    check(json.find("\"truncated\":true") != std::string::npos && r.reason.view().size() == 48, "token bound");
    check(json.find('\n') == json.size() - 1, "JSONL line injection");
    check(l::Token("\xc3\xa9").view() == "??", "non ASCII identifier policy");
}
void bounds() {
    auto state = std::make_shared<log_test::State>();
    l::Logger logger({2, l::Level::info}, std::make_unique<log_test::GateSink>(state));
    log_test::Release release{state};
    submit(logger); check(state->wait(), "sink not entered");
    check(state->writer != std::this_thread::get_id(), "producer performed I/O");
    check(logger.write(record(2)) && logger.write(record(3)), "queue should fit two records");
    for (int i = 0; i < 100; ++i) check(!logger.write(record(4)), "full queue accepted record");
    const auto stats = logger.stats();
    check(stats.accepted == 3 && stats.dropped_full == 100 && stats.queued == 2 && stats.peak_queued == 2,
          "queue accounting");
    state->open(); logger.close();
    check(logger.stats().written == 3 && logger.stats().queued == 0, "close did not drain");
    check(state->lines.size() == 3 && state->lines[2].find("\"session_id\":3") != std::string::npos, "FIFO changed");
}
void levels() {
    std::ostringstream stream;
    l::Logger logger({8, l::Level::warning}, l::stream_sink(stream));
    auto r = record(); check(!logger.write(r), "info not filtered");
    r.level = l::Level::error; submit(logger, r); logger.close(); logger.close();
    check(!logger.write(r), "closed logger accepted");
    const auto stats = logger.stats();
    check(stats.filtered == 1 && stats.dropped_closed == 1 && stats.accepted == 1 && stats.written == 1, "filter stats");
    l::Logger disabled({1, l::Level::off}, l::stream_sink(stream));
    check(!disabled.write(r) && disabled.stats().filtered == 1, "off not filtered");
    bool rejected = false;
    try { l::Logger invalid({0}, l::stream_sink(stream)); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "zero queue accepted");
}
struct FailingSink final : l::Sink {
    int calls{};
    bool write(std::string_view) override {
        ++calls;
        if (calls == 1) throw std::runtime_error("sink failure");
        return calls > 2;
    }
    bool flush() override { throw std::runtime_error("flush failure"); }
};
void failures() {
    l::Logger logger({8}, std::make_unique<FailingSink>());
    for (int i = 0; i < 3; ++i) submit(logger);
    logger.close(); const auto stats = logger.stats();
    check(stats.accepted == 3 && stats.written == 1 && stats.write_failed == 2 && stats.flush_failed == 1,
          "sink exception/failure accounting");
    check(!logger.write(record()), "closed after failed flush accepted");
}
void concurrency() {
    std::ostringstream stream;
    l::Logger logger({32}, l::stream_sink(stream));
    std::atomic<bool> begin{false};
    std::atomic<int> ready{};
    std::atomic<std::uint64_t> attempts{};
    std::vector<std::jthread> producers;
    for (int i = 0; i < 8; ++i) producers.emplace_back([&] {
        for (int j = 0; j < 100; ++j) {
            do { ++attempts; } while (!logger.write(record()));
        }
        ++ready;
        while (!begin) std::this_thread::yield();
        for (int j = 0; j < 5000; ++j) { ++attempts; (void)logger.write(record()); }
    });
    while (ready != 8) std::this_thread::yield();
    begin = true;
    std::jthread close1([&] { logger.close(); });
    std::jthread close2([&] { logger.close(); });
    producers.clear(); close1.join(); close2.join();
    const auto stats = logger.stats();
    check(stats.accepted + stats.dropped_full + stats.dropped_closed == attempts, "lost counter update");
    check(stats.accepted >= 800 && stats.accepted == stats.written && stats.peak_queued <= 32 && stats.queued == 0, "concurrent drain accounting");
    std::istringstream lines(stream.str()); std::string line; std::uint64_t sequence = 0;
    while (std::getline(lines, line)) {
        ++sequence;
        check(line.find("\"sequence\":" + std::to_string(sequence) + ",") != std::string::npos, "sequence ordering");
    }
    check(sequence == stats.written, "written line count");
}
void file() {
    const auto path = std::filesystem::temp_directory_path() /
        ("mo-log-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".jsonl");
    struct Remove { std::filesystem::path path; ~Remove() { std::error_code e; std::filesystem::remove(path, e); } } cleanup{path};
    for (int pass = 0; pass < 2; ++pass) {
        l::Logger logger({8}, l::file_sink(path)); submit(logger, record(static_cast<std::uint64_t>(pass)));
        // destructor의 drain과 append를 검사한다.
    }
    std::ifstream in(path); std::string line; int lines = 0;
    std::set<std::string> runs;
    while (std::getline(in, line)) {
        ++lines; check(line.front() == '{' && line.back() == '}', "invalid log line");
        const auto start = line.find("\"run_id\":");
        check(start != std::string::npos, "missing run id");
        runs.insert(line.substr(start, line.find(',', start) - start));
    }
    check(runs.size() == 2, "appended logger instances not distinguishable");
    check(lines == 2, "file append/destructor drain");
    bool failed = false;
    try { auto sink = l::file_sink(path / "missing" / "file"); } catch (const std::runtime_error&) { failed = true; }
    check(failed, "open failure hidden");
}
}
int main(int argc, char** argv) {
    try {
        const std::string test = argc == 2 ? argv[1] : "";
        if (test == "encoding") encoding(); else if (test == "bounds") bounds();
        else if (test == "levels") levels(); else if (test == "failures") failures();
        else if (test == "concurrency") concurrency(); else if (test == "file") file();
        else throw std::runtime_error("unknown test");
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

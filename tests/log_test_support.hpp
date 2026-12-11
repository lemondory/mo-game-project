#pragma once
#include "log.hpp"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace log_test {
struct State {
    std::mutex mutex;
    std::condition_variable changed;
    bool entered{}, released{};
    std::vector<std::string> lines;
    std::thread::id writer;
    void open() { std::lock_guard lock(mutex); released = true; changed.notify_all(); }
    bool wait() {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, std::chrono::seconds(5), [&] { return entered; });
    }
};
struct Release {
    std::shared_ptr<State> state;
    ~Release() { state->open(); }
};
struct GateSink final : mo::log::Sink {
    std::shared_ptr<State> state;
    explicit GateSink(std::shared_ptr<State> value) : state(std::move(value)) {}
    bool write(std::string_view line) override {
        std::unique_lock lock(state->mutex);
        state->entered = true; state->writer = std::this_thread::get_id(); state->changed.notify_all();
        state->changed.wait(lock, [&] { return state->released; });
        state->lines.emplace_back(line);
        return true;
    }
    bool flush() override { return true; }
};
inline bool prime(mo::log::Logger& logger, State& state) {
    mo::log::Record record; record.event = mo::log::Token("test_gate");
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!logger.write(record)) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::yield();
    }
    return state.wait();
}
} // namespace

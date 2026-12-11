#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>

namespace mo::log {
enum class Level { debug, info, warning, error, off };
// 자유 형식 본문 대신 짧은 ASCII 식별자를 기록한다. 비 ASCII 바이트는 '?'로 치환한다.
// 복사 후 원본의 수명에 의존하지 않으며, 긴 입력의 잘림은 JSON에도 표시한다.
class Token {
    std::array<char, 48> bytes{};
    std::uint8_t size{};
public:
    bool truncated{};
    Token() = default;
    Token(std::string_view value) noexcept;
    std::string_view view() const noexcept { return {bytes.data(), size}; }
};
struct Record {
    Level level{Level::info};
    Token run_id, event, reason, transport_reason, error_category;
    std::int64_t timestamp_us{}; // logger가 수락할 때의 Unix 시각. 정렬에는 sequence를 사용한다.
    std::uint64_t sequence{}, host_id{}, session_id{}, generation{};
    int error_code{};
    std::uint64_t frames{}, received_bytes{}, completed_send_bytes{}, send_blocks{};
    std::uint64_t accepted{}, closed{}, accept_pauses{}, active{}, reserved_buffer_bytes{};
};
struct Config {
    std::size_t queue_capacity{1024}; // 고정 크기 Record 개수. 진행 중 출력 1개는 별도다.
    Level minimum{Level::info};
};
struct Stats {
    std::uint64_t accepted{}, written{}, write_failed{}, flush_failed{};
    std::uint64_t filtered{}, dropped_full{}, dropped_closed{};
    std::size_t queued{}, peak_queued{};
};
class Sink {
public:
    virtual ~Sink() = default;
    // logger worker 한 개만 호출한다. 예외/false는 집계하고 재시도하지 않는다.
    virtual bool write(std::string_view json_line) = 0;
    virtual bool flush() = 0;
};
// stream은 logger보다 오래 살아야 하고 다른 스레드에서 동시에 쓰면 안 된다.
std::unique_ptr<Sink> stream_sink(std::ostream& stream);
// append 모드. 파일 열기 실패는 생성 시 예외로 알린다. rotation은 외부 수집기의 책임이다.
std::unique_ptr<Sink> file_sink(const std::filesystem::path& path);
std::string json_line(const Record& record);

class Logger {
public:
    explicit Logger(Config config, std::unique_ptr<Sink> sink);
    ~Logger();
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    // I/O·동적 할당·큐 공간 대기 없이 수락한다. 큐 갱신만 짧은 mutex로 보호한다.
    // 큐가 가득 찼으면 새 로그를 버린다. lock-free/실시간 실행 보장은 아니다.
    // true는 큐 수락이며 디스크 저장 보장이 아니다. 중요도와 관계없이 동일한 유실 정책이다.
    [[nodiscard]] bool write(Record record) noexcept;
    [[nodiscard]] Stats stats() const noexcept;
    // 새 로그를 거절하고 수락한 로그를 출력·flush한 뒤 worker를 join한다. 중복/동시 호출 가능.
    // 앱 소유자가 네트워크 종료 통지 후 I/O worker 밖에서 호출한다. sink가 막히면 기다린다.
    // sink 내부 호출과 파괴/다른 공개 함수의 경합은 허용하지 않는다.
    void close();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // mo::log

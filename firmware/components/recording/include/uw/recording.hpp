/**
 * @file recording.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include "uw/ports.hpp"
namespace uw {
enum class RecordType : std::uint8_t {
    acceleration = 1,
    gyro = 2,
    magnetic = 3,
    pressure_raw = 4,
    voltage = 5,
    diagnostics = 6
};
enum RecordFlags : std::uint8_t { estimated_time = 1, overflow = 2, native_axes = 4 };
struct Record {
    std::array<std::uint8_t, 12> bytes{};
    static Record vector(RecordType type, std::uint32_t time, Vec3i v, std::uint8_t flags = native_axes);
    static Record pressure(std::uint32_t time, std::uint32_t d1, std::uint32_t d2);
};
struct Page {
    static constexpr std::uint32_t magic = 0x47505755u, marker = 0xc0dec0deu;
    static constexpr unsigned records_per_page = 19;
    std::array<std::uint8_t, 256> bytes{};
    void initialize(std::uint8_t type, std::uint32_t sequence, std::uint32_t session);
    void seal(std::uint16_t count, std::uint16_t payload_size);
    bool valid() const;
    bool erased() const;
};
struct SessionInfo {
    std::uint32_t id{}, start{}, end{}, records{};
    std::uint64_t utc_ms{};
    bool utc_valid{}, complete{};
};
class Recorder {
public:
    static constexpr std::size_t max_sessions = 64;
    Recorder(NorStorage &storage, Clock &clock, std::uint32_t limit)
        : storage_(storage), clock_(clock), limit_(limit) {}
    Status recover();
    Status start(const std::uint8_t *metadata, std::size_t n);
    bool append(const Record &r);
    void stop() {
        if (active_)
            stopping_ = true;
    }
    Status poll();
    Status start_clear(std::uint32_t &bytes_to_erase);
    Status poll_clear();
    bool active() const { return active_; }
    bool clearing() const { return clearing_; }
    bool busy() const { return writing_ || active_ || clearing_; }
    Status error() const { return error_; }
    std::uint32_t end_address() const { return clearing_ ? clear_remaining_ : address_ + (writing_ ? 256u : 0u); }
    std::uint32_t session() const { return session_; }
    std::uint32_t committed_records() const { return committed_; }
    std::uint32_t dropped() const { return dropped_; }
    std::size_t queued() const { return queue_.size(); }
    std::size_t session_count() const { return session_count_; }
    const SessionInfo &session_info(std::size_t index) const { return sessions_[index]; }
    bool sessions_truncated() const { return sessions_truncated_; }

private:
    void record_page(std::uint32_t page_address, const Page &page);
    Status launch();
    Status launch_clear_step();
    Status fail(Status status);
    NorStorage &storage_;
    Clock &clock_;
    std::uint32_t limit_;
    Ring<Record, 1024> queue_;
    Page page_{};
    std::array<SessionInfo, max_sessions> sessions_{};
    std::size_t session_count_{};
    bool sessions_truncated_{};
    std::uint32_t address_{}, sequence_{}, session_{}, committed_{}, dropped_{}, deadline_{}, last_flush_{};
    std::uint32_t clear_cursor_{}, clear_remaining_{}, clear_deadline_{};
    std::uint16_t pending_count_{};
    bool active_{}, stopping_{}, writing_{}, clearing_{};
    Status error_{Status::ok};
};
} // namespace uw
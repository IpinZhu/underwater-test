/**
 * @file utc.hpp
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
struct UtcCalendar {
    std::uint16_t year{};
    std::uint8_t month{}, day{}, hour{}, minute{}, second{};
};
inline constexpr std::uint64_t utc_min_ms = 1577836800000ull;
inline constexpr std::uint64_t utc_max_ms = 4102444800000ull;
bool utc_to_calendar(std::uint64_t epoch_ms, UtcCalendar &out);
bool utc_from_calendar(const UtcCalendar &date, std::uint64_t &seconds);
void put64(std::uint8_t *out, std::uint64_t value);
class RtcPort {
public:
    virtual ~RtcPort() = default;
    virtual bool set(const UtcCalendar &date) = 0;
    virtual bool read(UtcCalendar &date, std::uint16_t &ticks) = 0;
};
class UtcClock {
public:
    UtcClock(RtcPort &rtc, Clock &clock) : rtc_(rtc), clock_(clock) {}
    bool set(std::uint64_t epoch_ms);
    bool read(std::uint64_t &epoch_ms);
    bool valid() const { return valid_; }
    void anchor(std::uint8_t *metadata, std::uint32_t origin_us);

private:
    RtcPort &rtc_;
    Clock &clock_;
    std::int32_t phase_ms_{};
    bool valid_{};
};
} // namespace uw

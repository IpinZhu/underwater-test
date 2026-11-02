/**
 * @file utc.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/utc.hpp"
namespace uw {
namespace {
bool leap(unsigned year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); }
unsigned month_days(unsigned year, unsigned month) {
    constexpr unsigned lengths[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return lengths[month - 1] + (month == 2 && leap(year));
}
} // namespace
bool utc_to_calendar(std::uint64_t epoch_ms, UtcCalendar &out) {
    if (epoch_ms < utc_min_ms || epoch_ms >= utc_max_ms)
        return false;
    auto seconds = epoch_ms / 1000;
    auto days = seconds / 86400;
    seconds %= 86400;
    unsigned year = 1970;
    while (days >= (leap(year) ? 366u : 365u))
        days -= leap(year++) ? 366u : 365u;
    unsigned month = 1;
    while (days >= month_days(year, month))
        days -= month_days(year, month++);
    out = {static_cast<std::uint16_t>(year), static_cast<std::uint8_t>(month),
           static_cast<std::uint8_t>(days + 1), static_cast<std::uint8_t>(seconds / 3600),
           static_cast<std::uint8_t>(seconds / 60 % 60), static_cast<std::uint8_t>(seconds % 60)};
    return true;
}
bool utc_from_calendar(const UtcCalendar &date, std::uint64_t &seconds) {
    if (date.year < 2020 || date.year > 2099 || date.month < 1 || date.month > 12 || date.day < 1 ||
        date.day > month_days(date.year, date.month) || date.hour > 23 || date.minute > 59 || date.second > 59)
        return false;
    std::uint64_t days = 0;
    for (unsigned year = 1970; year < date.year; ++year)
        days += leap(year) ? 366u : 365u;
    for (unsigned month = 1; month < date.month; ++month)
        days += month_days(date.year, month);
    days += date.day - 1u;
    seconds = (days * 24u + date.hour) * 3600u + date.minute * 60u + date.second;
    return true;
}
void put64(std::uint8_t *out, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        out[i] = static_cast<std::uint8_t>(value >> (i * 8));
}
bool UtcClock::set(std::uint64_t epoch_ms) {
    valid_ = false;
    UtcCalendar date{};
    if (!utc_to_calendar(epoch_ms, date) || !rtc_.set(date))
        return false;
    UtcCalendar actual{};
    std::uint16_t ticks{};
    std::uint64_t seconds{};
    if (!rtc_.read(actual, ticks) || ticks > 249 || !utc_from_calendar(actual, seconds))
        return false;
    // HAL_RTC_SetTime may leave the subsecond counter in a different phase;
    // calibrate instead of assuming the requested subsecond survived.
    const auto raw_ms = static_cast<std::int64_t>(seconds * 1000 + static_cast<std::uint64_t>(ticks) * 4);
    const auto phase = static_cast<std::int64_t>(epoch_ms) - raw_ms;
    if (phase < -2000 || phase > 2000)
        return false;
    phase_ms_ = static_cast<std::int32_t>(phase);
    valid_ = true;
    return true;
}
bool UtcClock::read(std::uint64_t &epoch_ms) {
    epoch_ms = 0;
    if (!valid_)
        return false;
    UtcCalendar date{};
    std::uint16_t ticks{};
    std::uint64_t seconds{};
    if (!rtc_.read(date, ticks) || ticks > 249 || !utc_from_calendar(date, seconds)) {
        valid_ = false;
        return false;
    }
    const auto raw_ms = static_cast<std::int64_t>(seconds * 1000 + static_cast<std::uint64_t>(ticks) * 4);
    const auto result = raw_ms + phase_ms_;
    if (result < static_cast<std::int64_t>(utc_min_ms) || result >= static_cast<std::int64_t>(utc_max_ms)) {
        valid_ = false;
        return false;
    }
    epoch_ms = static_cast<std::uint64_t>(result);
    return true;
}
void UtcClock::anchor(std::uint8_t *metadata, std::uint32_t origin_us) {
    const auto before = clock_.micros();
    std::uint64_t epoch_ms{};
    const bool synchronized = read(epoch_ms);
    const auto after = clock_.micros();
    if (synchronized) {
        const auto elapsed = static_cast<std::uint32_t>(before - origin_us +
                                                         static_cast<std::uint32_t>(after - before) / 2) / 1000;
        if (epoch_ms >= elapsed) {
            put64(metadata + 52, epoch_ms - elapsed);
            metadata[60] = 1;
        }
    }
}
} // namespace uw

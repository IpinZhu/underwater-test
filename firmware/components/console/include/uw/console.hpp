/**
 * @file console.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include "uw/core.hpp"
namespace uw {
enum class CommandType {
    help, info, status, sessions, start, stop, clear, erase, dump, zero, sensors, flash_test, config,
    config_set, config_save, time, time_set, invalid
};
struct Command {
    CommandType type{CommandType::invalid};
    std::uint32_t address{}, size{}, duration_s{}, autostart{}, surface_pa{};
    std::uint64_t utc_ms{};
};
Command parse_command(const char *line);
class LineReader {
public:
    bool feed(char c);
    // A truncated line must never be parsed as a command.
    void discard_line();
    const char *line() const { return text_.data(); }

private:
    std::array<char, 96> text_{};
    std::size_t size_{};
    bool discard_{};
};
} // namespace uw
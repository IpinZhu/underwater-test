#pragma once
#include <cstdint>
namespace uw::config {
inline constexpr std::uint32_t flash_bytes = 32u * 1024 * 1024;
inline constexpr std::uint32_t test_sector = flash_bytes - 4096;
inline constexpr std::uint32_t recording_limit_us = 600000000u;
inline constexpr std::uint32_t fifo_poll_us = 2000;
inline constexpr std::uint32_t uart_baud = 115200;
inline constexpr std::uint8_t magnetometer_address = 0x1e;
inline constexpr std::uint8_t pressure_address = 0x76;
// No board-axis rotation is assumed: the log stores sensor-native axes.
} // namespace uw::config
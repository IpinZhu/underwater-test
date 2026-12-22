/**
 * @file config.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include <cstdint>
namespace uw::config {
inline constexpr std::uint32_t flash_bytes = 32u * 1024 * 1024;
inline constexpr std::uint32_t test_sector = flash_bytes - 4096;
inline constexpr std::uint32_t fifo_poll_us = 2000;
inline constexpr std::uint32_t uart_baud = 460800;
inline constexpr std::uint8_t magnetometer_address = 0x1e;
inline constexpr std::uint8_t pressure_address = 0x76;
// No board-axis rotation is assumed: the log stores sensor-native axes.
} // namespace uw::config
/**
 * @file ports.hpp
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
class Clock {
public:
    virtual ~Clock() = default;
    virtual std::uint32_t micros() const = 0;
    virtual void delay_ms(std::uint32_t ms) = 0;
};
// Each exchange owns CS for the whole frame, including error cleanup.
class SpiDevice {
public:
    virtual ~SpiDevice() = default;
    virtual Status exchange(const std::uint8_t *tx, std::uint8_t *rx, std::size_t size) = 0;
};
// Bus address is bound by the adapter.
class I2cDevice {
public:
    virtual ~I2cDevice() = default;
    virtual Status write(const std::uint8_t *data, std::size_t size) = 0;
    virtual Status read(std::uint8_t *data, std::size_t size) = 0;
    virtual Status read_register(std::uint8_t reg, std::uint8_t *data, std::size_t size) = 0;
};
class NorStorage {
public:
    virtual ~NorStorage() = default;
    virtual std::uint32_t capacity() const = 0;
    virtual Status ready(bool &ready) = 0;
    virtual Status read(std::uint32_t address, std::uint8_t *data, std::size_t size) = 0;
    // Return once accepted. Call ready() to detect completion.
    virtual Status program(std::uint32_t address, const std::uint8_t *data, std::size_t size) = 0;
    virtual Status erase_sector(std::uint32_t address) = 0;
    virtual Status erase_block(std::uint32_t address) = 0;
    virtual Status erase_all() = 0;
};
} // namespace uw
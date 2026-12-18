/**
 * @file w25q256.hpp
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
class W25q256 final : public NorStorage {
public:
    static constexpr std::uint32_t bytes = 32u * 1024 * 1024;
    W25q256(SpiDevice &bus, Clock &clock) : bus_(bus), clock_(clock) {}
    Status initialize();
    std::uint32_t capacity() const override { return bytes; }
    Status ready(bool &out) override;
    Status read(std::uint32_t address, std::uint8_t *out, std::size_t n) override;
    Status program(std::uint32_t address, const std::uint8_t *in, std::size_t n) override;
    Status erase_sector(std::uint32_t address) override;
    Status erase_block(std::uint32_t address) override;
    Status erase_all() override;

private:
    Status write_enable();
    Status begin_command(std::uint8_t op, std::uint32_t address, bool addressed);
    SpiDevice &bus_;
    Clock &clock_;
};
} // namespace uw
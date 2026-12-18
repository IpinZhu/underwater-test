/**
 * @file w25q256.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/w25q256.hpp"
namespace uw {
Status W25q256::initialize() {
    const auto start = clock_.micros();
    bool idle = false;
    do {
        const auto s = ready(idle);
        if (!good(s))
            return s;
        if (!idle)
            clock_.delay_ms(1);
    } while (!idle && clock_.micros() - start < 2000000);
    if (!idle)
        return Status::timeout; // Never reset/erase a busy device automatically.
    const std::uint8_t tx[]{0x9f, 0, 0, 0};
    std::uint8_t rx[4]{};
    const auto s = bus_.exchange(tx, rx, 4);
    if (!good(s))
        return s;
    return rx[1] == 0xef && (rx[2] == 0x40 || rx[2] == 0x70) && rx[3] == 0x19 ? Status::ok
                                                                              : Status::wrong_device;
}
Status W25q256::ready(bool &out) {
    const std::uint8_t tx[]{0x05, 0};
    std::uint8_t rx[2]{};
    const auto s = bus_.exchange(tx, rx, 2);
    out = good(s) && !(rx[1] & 1);
    return s;
}
Status W25q256::write_enable() {
    bool idle{};
    auto s = ready(idle);
    if (!good(s))
        return s;
    if (!idle)
        return Status::busy;
    const std::uint8_t tx[]{0x06};
    std::uint8_t rx[2]{};
    s = bus_.exchange(tx, rx, 1);
    if (!good(s))
        return s;
    const std::uint8_t status[]{0x05, 0};
    s = bus_.exchange(status, rx, 2);
    if (!good(s))
        return s;
    return (rx[1] & 2) ? Status::ok : Status::io;
}
Status W25q256::read(std::uint32_t address, std::uint8_t *out, std::size_t n) {
    if (!out || !n || address >= bytes || n > bytes - address)
        return Status::invalid;
    bool idle{};
    auto s = ready(idle);
    if (!good(s))
        return s;
    if (!idle)
        return Status::busy;
    while (n) {
        const std::size_t part = n > 256 ? 256 : n;
        std::array<std::uint8_t, 261> tx{}, rx{};
        tx[0] = 0x13; // Dedicated 4-byte-address read: independent of persistent address mode.
        for (unsigned i = 0; i < 4; ++i)
            tx[1 + i] = address >> (24 - 8 * i);
        s = bus_.exchange(tx.data(), rx.data(), part + 5);
        if (!good(s))
            return s;
        std::memcpy(out, rx.data() + 5, part);
        out += part;
        address += part;
        n -= part;
    }
    return Status::ok;
}
Status W25q256::program(std::uint32_t address, const std::uint8_t *in, std::size_t n) {
    if (!in || !n || n > 256 || address >= bytes || n > bytes - address || (address & 255) + n > 256)
        return Status::invalid;
    auto s = write_enable();
    if (!good(s))
        return s;
    std::array<std::uint8_t, 261> tx{}, rx{};
    tx[0] = 0x12; // Dedicated 4-byte page program.
    for (unsigned i = 0; i < 4; ++i)
        tx[1 + i] = address >> (24 - 8 * i);
    std::memcpy(tx.data() + 5, in, n);
    return bus_.exchange(tx.data(), rx.data(), n + 5);
}
Status W25q256::begin_command(std::uint8_t op, std::uint32_t address, bool addressed) {
    auto s = write_enable();
    if (!good(s))
        return s;
    std::uint8_t tx[5]{op}, rx[5]{};
    for (unsigned i = 0; i < 4; ++i)
        tx[1 + i] = address >> (24 - 8 * i);
    return bus_.exchange(tx, rx, addressed ? 5 : 1);
}
Status W25q256::erase_sector(std::uint32_t address) {
    if (address >= bytes || (address & 4095))
        return Status::invalid;
    return begin_command(0x21, address, true);
}
Status W25q256::erase_block(std::uint32_t address) {
    if (address >= bytes || (address & 65535u))
        return Status::invalid;
    return begin_command(0xdc, address, true);
}
Status W25q256::erase_all() { return begin_command(0xc7, 0, false); }
} // namespace uw
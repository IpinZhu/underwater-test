/**
 * @file lis2mdl.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/lis2mdl.hpp"
namespace uw {
Status Lis2mdl::write(std::uint8_t reg, std::uint8_t value) {
    const std::uint8_t tx[]{reg, value};
    return bus_.write(tx, 2);
}
Status Lis2mdl::initialize() {
    std::uint8_t id{};
    auto s = bus_.read_register(0x4f, &id, 1);
    if (!good(s))
        return s;
    if (id != 0x40)
        return Status::wrong_device;
    s = write(0x60, 0x20);
    if (!good(s))
        return s;
    clock_.delay_ms(10);
    s = write(0x60, 0x8c);
    if (!good(s))
        return s; // temperature compensation, 100Hz continuous
    s = write(0x61, 0x02);
    if (!good(s))
        return s;             // offset cancellation
    return write(0x62, 0x11); // block data update + DRDY, little endian
}
Status Lis2mdl::sample(Vec3i &out, bool &fresh) {
    fresh = false;
    std::uint8_t status{};
    auto s = bus_.read_register(0x67, &status, 1);
    if (!good(s))
        return s;
    if (!(status & 0x08))
        return Status::ok;
    std::uint8_t raw[6]{};
    s = bus_.read_register(0x68, raw, 6);
    if (good(s)) {
        out = decode_vec(raw);
        fresh = true;
    }
    return s;
}
} // namespace uw
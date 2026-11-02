/**
 * @file bmi088.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/bmi088.hpp"
namespace uw {
Status Bmi088::read(SpiDevice &bus, bool accel, std::uint8_t reg, std::uint8_t *out, std::size_t n) {
    if (!out || !n || n > 256)
        return Status::invalid;
    std::array<std::uint8_t, 258> tx{}, rx{};
    const std::size_t offset = accel ? 2 : 1;
    tx[0] = reg | 0x80;
    const auto s = bus.exchange(tx.data(), rx.data(), n + offset);
    if (good(s))
        std::memcpy(out, rx.data() + offset, n);
    return s;
}
Status Bmi088::write(SpiDevice &bus, std::uint8_t reg, std::uint8_t value) {
    const std::uint8_t tx[]{reg, value};
    std::uint8_t rx[2]{};
    const auto s = bus.exchange(tx, rx, 2);
    clock_.delay_ms(1);
    return s;
}
Status Bmi088::initialize() {
    std::uint8_t id{};
    clock_.delay_ms(50);
    // First acceleration CS read selects SPI; reset returns it to I2C default.
    auto s = read(accel_, true, 0, &id, 1);
    if (!good(s))
        return s;
    s = write(accel_, 0x7e, 0xb6);
    if (!good(s))
        return s;
    s = write(gyro_, 0x14, 0xb6);
    if (!good(s))
        return s;
    clock_.delay_ms(50);
    s = read(accel_, true, 0, &id, 1);
    if (!good(s))
        return s;
    s = read(accel_, true, 0, &id, 1);
    if (!good(s))
        return s;
    if (id != 0x1e)
        return Status::wrong_device;
    s = read(gyro_, false, 0, &id, 1);
    if (!good(s))
        return s;
    if (id != 0x0f)
        return Status::wrong_device;
    const std::uint8_t acc[][2] = {
        {0x7c, 0x00}, {0x7d, 0x04}, {0x40, 0xac}, // active, 1600 Hz normal bandwidth
        {0x41, 0x03}, {0x53, 0x0a}, {0x58, 0x04}  // +/-24g, INT1 push-pull active high, DRDY
    };
    for (const auto &r : acc) {
        s = write(accel_, r[0], r[1]);
        if (!good(s))
            return s;
    }
    const std::uint8_t gyr[][2] = {
        {0x11, 0x00}, {0x0f, 0x00}, {0x10, 0x02}, // normal, +/-2000dps, 1000Hz/116Hz
        {0x16, 0x01}, {0x18, 0x01}, {0x15, 0x80}  // INT3 push-pull active high, DRDY
    };
    for (const auto &r : gyr) {
        s = write(gyro_, r[0], r[1]);
        if (!good(s))
            return s;
    }
    clock_.delay_ms(50);
    return reset_fifos();
}
Status Bmi088::reset_fifos() {
    auto s = write(accel_, 0x7e, 0xb0);
    if (!good(s))
        return s;
    s = write(accel_, 0x48, 0x02);
    if (!good(s))
        return s;
    s = write(accel_, 0x49, 0x50);
    if (!good(s))
        return s;                    // acc enabled, reserved bit 4 retained
    return write(gyro_, 0x3e, 0x80); // gyro stream, XYZ
}
Status Bmi088::acceleration(Vec3i &out) {
    std::uint8_t raw[6]{};
    const auto s = read(accel_, true, 0x12, raw, 6);
    if (good(s))
        out = decode_vec(raw);
    return s;
}
Status Bmi088::angular_velocity(Vec3i &out) {
    std::uint8_t raw[6]{};
    const auto s = read(gyro_, false, 0x02, raw, 6);
    if (good(s))
        out = decode_vec(raw);
    return s;
}
Status Bmi088::accel_fifo(FifoBatch &out) {
    out = {};
    std::uint8_t len[2]{};
    auto s = read(accel_, true, 0x24, len, 2);
    if (!good(s))
        return s;
    const std::size_t available = get16(len) & 0x3fffu;
    if (available < 7)
        return Status::ok;
    std::size_t n = available > 224 ? 224 : available;
    // Do not over-read into sensor-time frames. A partially read frame is repeated by the device.
    std::array<std::uint8_t, 224> bytes{};
    s = read(accel_, true, 0x26, bytes.data(), n);
    if (!good(s))
        return s;
    std::size_t p = 0;
    while (p < n && out.count < out.samples.size()) {
        const auto header = bytes[p++];
        if ((header & 0xfc) == 0x84) {
            if (p + 6 > n)
                break;
            out.samples[out.count++] = decode_vec(bytes.data() + p);
            p += 6;
        } else if (header == 0x44) {
            if (p + 3 > n)
                break;
            p += 3;
        } else if (header == 0x40) {
            if (p >= n)
                break;
            out.lost += bytes[p++];
        } else if (header == 0x48) {
            if (p >= n)
                break;
            ++p;
        } else if (header == 0x80)
            break;
        else
            return Status::corrupt;
    }
    out.remaining = available > p ? static_cast<std::uint16_t>((available - p) / 7) : 0;
    if (available >= 1024)
        ++out.lost;
    return Status::ok;
}
Status Bmi088::gyro_fifo(FifoBatch &out) {
    out = {};
    std::uint8_t status{};
    auto s = read(gyro_, false, 0x0e, &status, 1);
    if (!good(s))
        return s;
    const unsigned available = status & 0x7f;
    out.lost = (status & 0x80) ? 1 : 0;
    out.count = available > 32 ? 32 : available;
    out.remaining = available - out.count;
    if (!out.count)
        return Status::ok;
    std::array<std::uint8_t, 192> raw{};
    s = read(gyro_, false, 0x3f, raw.data(), out.count * 6);
    if (!good(s))
        return s;
    for (unsigned i = 0; i < out.count; ++i)
        out.samples[i] = decode_vec(raw.data() + i * 6);
    if (status & 0x80) {
        s = write(gyro_, 0x3e, 0x80);
        out.remaining = 0;
    }
    return s;
}
} // namespace uw
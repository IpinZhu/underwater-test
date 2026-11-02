/**
 * @file bmi088.hpp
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
struct FifoBatch {
    std::array<Vec3i, 32> samples{};
    std::uint16_t count{}, remaining{}, lost{};
};
class Bmi088 {
public:
    Bmi088(SpiDevice &accel, SpiDevice &gyro, Clock &clock) : accel_(accel), gyro_(gyro), clock_(clock) {}
    Status initialize();
    Status reset_fifos();
    Status acceleration(Vec3i &out);
    Status angular_velocity(Vec3i &out);
    Status accel_fifo(FifoBatch &out);
    Status gyro_fifo(FifoBatch &out);
    static constexpr float accel_g_per_lsb = 24.f / 32768.f;
    static constexpr float gyro_dps_per_lsb = 2000.f / 32768.f;

private:
    Status read(SpiDevice &bus, bool accel, std::uint8_t reg, std::uint8_t *out, std::size_t n);
    Status write(SpiDevice &bus, std::uint8_t reg, std::uint8_t value);
    SpiDevice &accel_;
    SpiDevice &gyro_;
    Clock &clock_;
};
} // namespace uw
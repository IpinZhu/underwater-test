/**
 * @file ms5837.hpp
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
struct PressureSample {
    std::uint32_t d1{}, d2{}, timestamp_us{};
    std::int32_t pressure_pa{}, temperature_centi_c{};
};
class Ms5837 {
public:
    Ms5837(I2cDevice &bus, Clock &clock) : bus_(bus), clock_(clock) {}
    Status initialize();
    Status poll(PressureSample &sample, bool &fresh);
    const std::array<std::uint16_t, 8> &coefficients() const { return prom_; }
    static std::uint8_t crc4(std::array<std::uint16_t, 8> prom);
    static Status compensate(const std::array<std::uint16_t, 8> &c, std::uint32_t d1, std::uint32_t d2,
                             PressureSample &out);
    static float depth_m(std::int32_t pa, std::int32_t surface_pa, float density = 997.f);

private:
    Status command(std::uint8_t cmd);
    Status adc(std::uint32_t &value);
    I2cDevice &bus_;
    Clock &clock_;
    std::array<std::uint16_t, 8> prom_{};
    enum class Phase { idle, temperature, pressure } phase_{Phase::idle};
    std::uint32_t deadline_{}, next_pressure_{}, last_temp_{}, d2_{};
};
} // namespace uw
/**
 * @file ms5837.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/ms5837.hpp"
namespace uw {
Status Ms5837::command(std::uint8_t cmd) { return bus_.write(&cmd, 1); }
Status Ms5837::adc(std::uint32_t &v) {
    auto s = command(0);
    if (!good(s))
        return s;
    std::uint8_t raw[3]{};
    s = bus_.read(raw, 3);
    if (good(s))
        v = (std::uint32_t(raw[0]) << 16) | (std::uint32_t(raw[1]) << 8) | raw[2];
    return s;
}
std::uint8_t Ms5837::crc4(std::array<std::uint16_t, 8> c) {
    c[0] &= 0x0fff;
    c[7] = 0;
    std::uint16_t rem = 0;
    for (unsigned i = 0; i < 16; ++i) {
        rem ^= (i & 1) ? (c[i >> 1] & 0xff) : (c[i >> 1] >> 8);
        for (unsigned j = 0; j < 8; ++j)
            rem = (rem & 0x8000) ? ((rem << 1) ^ 0x3000) : (rem << 1);
    }
    return (rem >> 12) & 0xf;
}
Status Ms5837::initialize() {
    auto s = command(0x1e);
    if (!good(s))
        return s;
    clock_.delay_ms(10);
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 7; ++i) {
        s = command(0xa0 + 2 * i);
        if (!good(s))
            return s;
        std::uint8_t raw[2]{};
        s = bus_.read(raw, 2);
        if (!good(s))
            return s;
        prom_[i] = (std::uint16_t(raw[0]) << 8) | raw[1];
        if (i && prom_[i] != 0 && prom_[i] != 0xffff)
            ++nonzero;
    }
    if (nonzero != 6 || crc4(prom_) != (prom_[0] >> 12))
        return Status::corrupt;
    phase_ = Phase::idle;
    d2_ = 0;
    next_pressure_ = clock_.micros();
    last_temp_ = 0;
    return Status::ok;
}
Status Ms5837::compensate(const std::array<std::uint16_t, 8> &c, std::uint32_t d1, std::uint32_t d2,
                          PressureSample &out) {
    if (!d1 || !d2 || d1 > 0xffffff || d2 > 0xffffff)
        return Status::invalid;
    const std::int64_t dt = std::int64_t(d2) - std::int64_t(c[5]) * 256;
    std::int64_t temp = 2000 + dt * c[6] / 8388608;
    std::int64_t sens = std::int64_t(c[1]) * 32768 + std::int64_t(c[3]) * dt / 256;
    std::int64_t off = std::int64_t(c[2]) * 65536 + std::int64_t(c[4]) * dt / 128;
    const auto delta = temp - 2000;
    std::int64_t ti{}, oi{}, si{};
    if (temp < 2000) {
        ti = 3 * dt * dt / 8589934592LL;
        oi = 3 * delta * delta / 2;
        si = 5 * delta * delta / 8;
        if (temp < -1500) {
            const auto cold = temp + 1500;
            oi += 7 * cold * cold;
            si += 4 * cold * cold;
        }
    } else {
        ti = 2 * dt * dt / 137438953472LL;
        oi = delta * delta / 16;
    }
    temp -= ti;
    sens -= si;
    off -= oi;
    // Formula yields 0.1 mbar = 10 Pa for the 30BA model.
    const auto pa = ((std::int64_t(d1) * sens / 2097152 - off) / 8192) * 10;
    out.d1 = d1;
    out.d2 = d2;
    out.temperature_centi_c = static_cast<std::int32_t>(temp);
    out.pressure_pa = static_cast<std::int32_t>(pa);
    return Status::ok;
}
Status Ms5837::poll(PressureSample &out, bool &fresh) {
    fresh = false;
    const auto now = clock_.micros();
    if (phase_ == Phase::idle) {
        if (!due(now, next_pressure_))
            return Status::ok;
        const bool temperature = !d2_ || now - last_temp_ >= 100000;
        const auto s = command(temperature ? 0x58 : 0x48);
        if (!good(s))
            return s;
        phase_ = temperature ? Phase::temperature : Phase::pressure;
        deadline_ = now + 9100;
        return Status::ok;
    }
    if (!due(now, deadline_))
        return Status::ok;
    std::uint32_t raw{};
    auto s = adc(raw);
    if (!good(s)) {
        phase_ = Phase::idle;
        return s;
    }
    if (phase_ == Phase::temperature) {
        d2_ = raw;
        last_temp_ = now;
        s = command(0x48);
        phase_ = good(s) ? Phase::pressure : Phase::idle;
        deadline_ = now + 9100;
        return s;
    }
    phase_ = Phase::idle;
    next_pressure_ += 20000;
    if (due(now, next_pressure_))
        next_pressure_ = now + 1000;
    s = compensate(prom_, raw, d2_, out);
    if (good(s)) {
        out.timestamp_us = now - 4550;
        fresh = true;
    } // estimated conversion midpoint
    return s;
}
float Ms5837::depth_m(std::int32_t pa, std::int32_t surface, float density) {
    return density > 0 ? (static_cast<float>(pa) - surface) / (density * 9.80665f) : 0.f;
}
} // namespace uw
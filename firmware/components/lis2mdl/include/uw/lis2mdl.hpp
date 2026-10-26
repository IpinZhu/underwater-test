#pragma once
#include "uw/ports.hpp"
namespace uw {
class Lis2mdl {
public:
    Lis2mdl(I2cDevice &bus, Clock &clock) : bus_(bus), clock_(clock) {}
    Status initialize();
    Status sample(Vec3i &out, bool &fresh);
    static constexpr float ut_per_lsb = 0.15f;

private:
    Status write(std::uint8_t reg, std::uint8_t value);
    I2cDevice &bus_;
    Clock &clock_;
};
} // namespace uw
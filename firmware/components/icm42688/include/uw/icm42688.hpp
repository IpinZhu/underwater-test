#pragma once
#include "uw/ports.hpp"

namespace uw {
struct ImuSample {
    Vec3i accel{}, gyro{};
    bool accel_valid{}, gyro_valid{};
};

struct ImuBatch {
    static constexpr unsigned period_us = 1000;
    std::array<ImuSample, 16> samples{};
    unsigned count{}, remaining{}, lost{};

    static constexpr bool edge_is_recent(std::uint32_t edge_time, std::uint32_t count_read_time) {
        return count_read_time - edge_time <= 2 * period_us;
    }

    // Keep invalid packet slots in the back-projection and share the result across both vectors.
    std::uint32_t time_at(std::uint32_t anchor, unsigned index) const {
        return anchor - (remaining + count - 1 - index) * period_us;
    }
};

class Icm42688 {
public:
    static constexpr unsigned odr_hz = 1000000 / ImuBatch::period_us;
    static constexpr unsigned accel_range_g = 16;
    static constexpr unsigned gyro_range_dps = 2000;

    Icm42688(SpiDevice &bus, Clock &clock) : bus_(bus), clock_(clock) {}
    Status initialize();
    Status reset_fifo();
    Status sample(ImuSample &out);
    Status fifo_count(std::uint16_t &bytes);
    Status read_fifo(std::uint16_t bytes, ImuBatch &out);

private:
    static constexpr unsigned packet_size = 16;
    Status read(std::uint8_t reg, std::uint8_t *out, std::size_t size);
    Status write(std::uint8_t reg, std::uint8_t value);
    Status configure(std::uint8_t reg, std::uint8_t value, std::uint8_t mask = 0xff);
    Status discard_fifo(ImuBatch &out);
    SpiDevice &bus_;
    Clock &clock_;
    bool fifo_ready_{};
};
} // namespace uw

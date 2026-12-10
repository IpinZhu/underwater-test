#include "uw/icm42688.hpp"
#include <algorithm>

namespace uw {
namespace {
constexpr std::uint8_t device_config = 0x11, int_config = 0x14, fifo_config = 0x16,
                       accel_data = 0x1f, int_status = 0x2d, fifo_count_high = 0x2e, fifo_data = 0x30,
                       signal_path_reset = 0x4b, intf_config0 = 0x4c, power_mgmt = 0x4e,
                       gyro_config0 = 0x4f, accel_config0 = 0x50, gyro_accel_config0 = 0x52,
                       tmst_config = 0x54, fifo_config1 = 0x5f, int_config1 = 0x64, int_source0 = 0x65,
                       who_am_i = 0x75, bank_select = 0x76;
constexpr std::uint8_t reset_done = 0x10, fifo_full = 0x02;
constexpr std::int16_t invalid_value = -32768;

std::uint16_t be16(const std::uint8_t *p) {
    return (std::uint16_t(p[0]) << 8) | p[1];
}
Vec3i vector(const std::uint8_t *p) {
    return {static_cast<std::int16_t>(be16(p)), static_cast<std::int16_t>(be16(p + 2)),
            static_cast<std::int16_t>(be16(p + 4))};
}
bool valid(Vec3i v) {
    return v.x != invalid_value && v.y != invalid_value && v.z != invalid_value;
}
ImuSample decode(const std::uint8_t *raw) {
    const auto accel = vector(raw), gyro = vector(raw + 6);
    return {accel, gyro, valid(accel), valid(gyro)};
}
} // namespace

Status Icm42688::read(std::uint8_t reg, std::uint8_t *out, std::size_t size) {
    constexpr auto buffer_size = ImuBatch{}.samples.size() * packet_size + 1;
    std::array<std::uint8_t, buffer_size> tx{}, rx;
    tx[0] = reg | 0x80;
    const auto status = bus_.exchange(tx.data(), rx.data(), size + 1);
    if (good(status))
        std::memcpy(out, rx.data() + 1, size);
    return status;
}

Status Icm42688::write(std::uint8_t reg, std::uint8_t value) {
    const std::uint8_t tx[]{reg, value};
    std::uint8_t rx[2];
    return bus_.exchange(tx, rx, sizeof(tx));
}

Status Icm42688::configure(std::uint8_t reg, std::uint8_t value, std::uint8_t mask) {
    auto status = write(reg, value);
    if (!good(status))
        return status;
    std::uint8_t actual{};
    status = read(reg, &actual, 1);
    return good(status) && (actual & mask) != value ? Status::corrupt : status;
}

Status Icm42688::initialize() {
    fifo_ready_ = false;
    clock_.delay_ms(2);
    auto status = configure(bank_select, 0, 0x07);
    if (!good(status))
        return status;
    status = write(device_config, 0x01);
    if (!good(status))
        return status;
    clock_.delay_ms(2); // No register access during software reset.
    std::uint8_t value{};
    status = read(int_status, &value, 1);
    if (!good(status) || !(value & reset_done))
        return good(status) ? Status::timeout : status;
    status = read(who_am_i, &value, 1);
    if (!good(status) || value != 0x47)
        return good(status) ? Status::wrong_device : status;

    constexpr std::uint8_t settings[][2] = {
        {int_source0, 0x00},        // Disable INT1 routes while configuring.
        {int_config, 0x03},         // INT1 active-high push-pull pulse.
        {int_config1, 0x00},        // Clear INT_ASYNC_RESET; use a 100 us pulse at 1 kHz.
        {intf_config0, 0x33},       // Invalid sentinel, big-endian data and byte count, SPI only.
        {gyro_config0, 0x06},       // ±2000 deg/s, 1 kHz.
        {accel_config0, 0x06},      // ±16 g, 1 kHz.
        {gyro_accel_config0, 0x11}, // Both UI low-pass filters at ODR/4.
        {tmst_config, 0x21},        // ODR timestamp enabled, no FSYNC, retain reset value of bit 5.
        {fifo_config1, 0x47},      // Partial-read resume, temperature and both sensors, 16-bit Packet 3.
        {power_mgmt, 0x0f},        // Both sensors in low-noise mode.
    };
    for (const auto &setting : settings) {
        status = configure(setting[0], setting[1]);
        if (!good(status))
            return status;
    }
    clock_.delay_ms(50); // No writes for the first 200 us; allow both sensors to settle.
    status = configure(int_source0, 0x08); // UI data ready, not FIFO watermark.
    return good(status) ? reset_fifo() : status;
}

Status Icm42688::reset_fifo() {
    fifo_ready_ = false;
    auto status = configure(fifo_config, 0x00, 0xc0);
    if (!good(status))
        return status;
    status = write(signal_path_reset, 0x02);
    if (!good(status))
        return status;
    clock_.delay_ms(2);
    std::uint8_t flags{};
    status = read(int_status, &flags, 1); // Clear a full event from before the flush.
    if (!good(status))
        return status;
    // Stop-on-full preserves the snapshot's queued bytes while SPI is reading them.
    status = configure(fifo_config, 0x80, 0xc0);
    if (!good(status))
        return status;
    std::uint8_t count[2];
    status = read(fifo_count_high, count, sizeof(count)); // Prime the first count after a flush.
    fifo_ready_ = good(status);
    return status;
}

Status Icm42688::sample(ImuSample &out) {
    std::uint8_t raw[12];
    const auto status = read(accel_data, raw, sizeof(raw));
    if (good(status))
        out = decode(raw);
    return status;
}

Status Icm42688::fifo_count(std::uint16_t &bytes) {
    bytes = 0;
    if (!fifo_ready_)
        return reset_fifo();
    std::uint8_t count[2];
    const auto status = read(fifo_count_high, count, sizeof(count));
    if (good(status))
        bytes = be16(count);
    return status;
}

Status Icm42688::discard_fifo(ImuBatch &out) {
    out = {};
    out.lost = 1;
    return reset_fifo();
}

Status Icm42688::read_fifo(std::uint16_t bytes, ImuBatch &out) {
    out = {};
    if (bytes > 2080 || bytes % packet_size)
        return discard_fifo(out);
    const auto available = bytes / packet_size;
    const auto count = std::min<unsigned>(available, out.samples.size());
    std::array<std::uint8_t, ImuBatch{}.samples.size() * packet_size> raw;
    if (count) {
        const auto status = read(fifo_data, raw.data(), count * packet_size);
        if (!good(status)) {
            fifo_ready_ = false; // A failed SPI transfer may have consumed a partial packet.
            out.lost = 1;
            return status;
        }
    }
    std::uint8_t flags{};
    const auto status = read(int_status, &flags, 1);
    if (!good(status)) {
        fifo_ready_ = false;
        out.lost = 1;
        return status;
    }
    if (flags & fifo_full)
        return discard_fifo(out);
    for (unsigned i = 0; i < count; ++i) {
        const auto *packet = raw.data() + i * packet_size;
        // Require the 16-byte, six-axis ODR-timestamp header. Other lengths cannot be indexed here.
        if ((packet[0] & 0xfc) != 0x68)
            return discard_fifo(out);
        // Temperature and device timestamp occupy bytes 13..15; timing is estimated from TIM2.
        auto sample = decode(packet + 1);
        if (packet[0] & 0x02)
            sample.accel_valid = false;
        if (packet[0] & 0x01)
            sample.gyro_valid = false;
        if (!sample.accel_valid || !sample.gyro_valid)
            ++out.lost;
        out.samples[i] = sample;
    }
    out.count = count;
    out.remaining = available - count;
    return Status::ok;
}
} // namespace uw

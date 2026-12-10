#include "fakes.hpp"
#include "uw/icm42688.hpp"
#include "uw/lis2mdl.hpp"
#include "uw/ms5837.hpp"
#include "uw/recording.hpp"
#include <cstdio>
#include <cstdlib>
#define REQUIRE(x)                                                                                           \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
namespace {
struct SensorI2c : uw::I2cDevice {
    std::array<std::uint16_t, 8> prom{0, 32768, 16384, 16000, 12000, 30000, 28000, 0};
    std::uint8_t cmd{}, conversion{};
    std::vector<std::vector<std::uint8_t>> writes;
    bool bad_id{}, corrupt_crc{};
    SensorI2c() { prom[0] = uw::Ms5837::crc4(prom) << 12; }
    uw::Status write(const std::uint8_t *p, std::size_t n) override {
        writes.emplace_back(p, p + n);
        cmd = p[0];
        if (n == 1 && ((cmd & 0xf0) == 0x40 || (cmd & 0xf0) == 0x50))
            conversion = cmd;
        return uw::Status::ok;
    }
    uw::Status read(std::uint8_t *p, std::size_t n) override {
        if ((cmd & 0xf0) == 0xa0 && n == 2) {
            auto word = prom[(cmd - 0xa0) / 2];
            if (corrupt_crc && cmd == 0xa2)
                word ^= 1;
            p[0] = word >> 8;
            p[1] = word;
            return uw::Status::ok;
        }
        if (cmd == 0 && n == 3) {
            const auto raw = (conversion & 0xf0) == 0x50 ? 7680000u : 4194304u;
            p[0] = raw >> 16;
            p[1] = raw >> 8;
            p[2] = raw;
            return uw::Status::ok;
        }
        return uw::Status::io;
    }
    uw::Status read_register(std::uint8_t r, std::uint8_t *p, std::size_t n) override {
        std::fill_n(p, n, 0);
        if (r == 0x4f)
            p[0] = bad_id ? 0 : 0x40;
        if (r == 0x67)
            p[0] = 0x08;
        if (r == 0x68 && n == 6) {
            p[0] = 1;
            p[2] = 2;
            p[4] = 3;
        }
        return uw::Status::ok;
    }
};
struct ImuSpi : uw::SpiDevice {
    explicit ImuSpi(FakeClock &c) : clock(c) { registers[0x76] = 2; }
    FakeClock &clock;
    std::array<std::uint8_t, 128> registers{};
    std::vector<std::uint8_t> fifo;
    std::uint8_t id{0x47}, reject_write{0xff};
    bool fail{}, fail_fifo{}, reset_ok{true};
    unsigned flushes{};
    std::uint32_t reset_at{}, power_on_at{};

    uw::Status exchange(const std::uint8_t *tx, std::uint8_t *rx, std::size_t n) override {
        std::fill_n(rx, n, 0);
        auto reg = tx[0] & 0x7f;
        const bool read = tx[0] & 0x80;
        if (fail || (fail_fifo && reg == 0x30))
            return uw::Status::io;
        if (reg != 0x76)
            REQUIRE(registers[0x76] == 0);
        if (reset_at)
            REQUIRE(clock.now - reset_at >= 1000);
        if (power_on_at && !read)
            REQUIRE(clock.now - power_on_at >= 200);
        if (!read) {
            REQUIRE(n == 2);
            if (reg != reject_write)
                registers[reg] = tx[1];
            if (reg == 0x11) {
                reset_at = clock.now;
                registers[0x2d] = reset_ok ? 0x10 : 0;
            } else if (reg == 0x4e) {
                power_on_at = clock.now;
            } else if (reg == 0x4b) {
                REQUIRE(registers[0x16] == 0 && tx[1] == 0x02);
                fifo.clear();
                ++flushes;
            }
        } else if (reg == 0x75) {
            REQUIRE(n == 2);
            rx[1] = id;
        } else if (reg == 0x2e) {
            REQUIRE(n == 3);
            rx[1] = fifo.size() >> 8;
            rx[2] = fifo.size();
        } else if (reg == 0x30) {
            REQUIRE(n > 1 && n - 1 <= fifo.size());
            std::copy_n(fifo.begin(), n - 1, rx + 1);
            fifo.erase(fifo.begin(), fifo.begin() + n - 1);
        } else {
            std::copy_n(registers.begin() + reg, n - 1, rx + 1);
            if (reg == 0x2d)
                registers[reg] = 0;
        }
        return uw::Status::ok;
    }

    void append(std::uint8_t header = 0x68, bool invalid_accel = false) {
        const std::uint8_t raw[]{header, std::uint8_t(invalid_accel ? 0x80 : 0x08), 0x00,
                                 0xff, 0xfe, 0x01, 0x2c, 0xfe, 0x00, 0x00, 0x01, 0x12, 0x34,
                                 0xff, 0xfe, 0xff};
        fifo.insert(fifo.end(), raw, raw + sizeof(raw));
    }
};

void test_imu_initialize() {
    FakeClock clock;
    ImuSpi spi(clock);
    uw::Icm42688 imu(spi, clock);
    spi.id = 0;
    REQUIRE(imu.initialize() == uw::Status::wrong_device);
    spi.id = 0x47;
    spi.reset_ok = false;
    REQUIRE(imu.initialize() == uw::Status::timeout);
    spi.reset_ok = true;
    spi.fail = true;
    REQUIRE(imu.initialize() == uw::Status::io);
    spi.fail = false;
    spi.reject_write = 0x50;
    REQUIRE(imu.initialize() == uw::Status::corrupt);
    spi.reject_write = 0xff;
    REQUIRE(uw::good(imu.initialize()));
    REQUIRE(spi.registers[0x4e] == 0x0f && spi.registers[0x4f] == 0x06 && spi.registers[0x50] == 0x06);
    REQUIRE(spi.registers[0x64] == 0 && spi.registers[0x65] == 0x08 && spi.registers[0x5f] == 0x47);
    REQUIRE(clock.now - spi.power_on_at >= 50000);
    spi.registers[0x20] = 0x42;
    spi.registers[0x25] = 0xf1;
    uw::ImuSample sample;
    REQUIRE(uw::good(imu.sample(sample)) && sample.accel.x == 0x42 && sample.gyro.x == -3840);
    std::puts("PASS ICM-42688-P single SPI, reset, bank, ID, config readback and direct registers");
}

void test_imu_fifo() {
    FakeClock clock;
    ImuSpi spi(clock);
    uw::Icm42688 imu(spi, clock);
    REQUIRE(uw::good(imu.initialize()));
    spi.append();
    REQUIRE(uw::good(imu.reset_fifo()));
    const auto read = [&imu](uw::ImuBatch &batch) {
        std::uint16_t bytes{};
        REQUIRE(uw::good(imu.fifo_count(bytes)));
        return imu.read_fifo(bytes, batch);
    };
    uw::ImuBatch batch;
    REQUIRE(uw::good(read(batch)) && batch.count == 0);
    spi.append();
    spi.append(0x68, true);
    spi.append(0x69);
    REQUIRE(uw::good(read(batch)) && batch.count == 3 && batch.lost == 2);
    REQUIRE(batch.samples[0].accel.x == 2048 && batch.samples[0].accel.y == -2);
    REQUIRE(batch.samples[0].gyro.x == -512 && batch.samples[0].gyro.z == 0x1234);
    REQUIRE(!batch.samples[1].accel_valid && batch.samples[1].gyro_valid);
    REQUIRE(batch.samples[2].accel_valid && !batch.samples[2].gyro_valid);
    REQUIRE(batch.time_at(500, 0) == std::uint32_t(500 - 2000));
    REQUIRE(batch.time_at(500, 2) == 500);
    REQUIRE(uw::ImuBatch::edge_is_recent(0xfffffff0u, 500));
    REQUIRE(!uw::ImuBatch::edge_is_recent(500, 2501));
    REQUIRE(uw::due(batch.time_at(500, 1), 0xfffff800u));
    REQUIRE(!uw::due(batch.time_at(500, 0), 0xfffffc00u));
    for (unsigned i = 0; i < 18; ++i)
        spi.append();
    std::uint16_t bytes{};
    REQUIRE(uw::good(imu.fifo_count(bytes)) && bytes == 288);
    spi.append(); // New frame after the snapshot is not part of this batch.
    REQUIRE(uw::good(imu.read_fifo(bytes, batch)) && batch.count == 16 && batch.remaining == 2);
    REQUIRE(batch.time_at(20000, 15) == 18000);
    REQUIRE(uw::good(read(batch)) && batch.count == 3 && batch.remaining == 0);
    for (auto header : {0x78, 0x40, 0x80}) {
        spi.append(header);
        REQUIRE(uw::good(read(batch)) && batch.count == 0 && batch.lost == 1 && spi.fifo.empty());
    }
    spi.fifo.push_back(0x68);
    REQUIRE(uw::good(read(batch)) && batch.lost == 1 && spi.fifo.empty());
    spi.append();
    spi.registers[0x2d] = 0x02;
    REQUIRE(uw::good(read(batch)) && batch.lost == 1 && batch.count == 0 && spi.fifo.empty());
    spi.append();
    spi.fail_fifo = true;
    REQUIRE(read(batch) == uw::Status::io && batch.lost == 1);
    spi.fail_fifo = false;
    REQUIRE(uw::good(read(batch)) && batch.count == 0 && spi.fifo.empty());
    spi.append();
    REQUIRE(uw::good(read(batch)) && batch.count == 1 && batch.lost == 0);
    std::puts("PASS ICM-42688-P FIFO batching, snapshot, headers, invalid samples, timer wrap and recovery");
}
} // namespace
unsigned extra_sensor_tests() {
    test_imu_initialize();
    test_imu_fifo();
    FakeClock clock;
    SensorI2c bus;
    uw::Ms5837 pressure(bus, clock);
    REQUIRE(uw::good(pressure.initialize()));
    bool fresh{};
    uw::PressureSample value;
    unsigned samples = 0;
    for (unsigned i = 0; i < 1000; ++i) {
        REQUIRE(uw::good(pressure.poll(value, fresh)));
        if (fresh) {
            ++samples;
            REQUIRE(value.pressure_pa == 1310720);
        }
        clock.now += 1000;
    }
    REQUIRE(samples >= 48 && samples <= 51);
    bus.corrupt_crc = true;
    REQUIRE(pressure.initialize() == uw::Status::corrupt);
    std::puts("PASS MS5837 PROM initialization, 50Hz state machine, invalid calibration rejection");
    SensorI2c magbus;
    uw::Lis2mdl mag(magbus, clock);
    REQUIRE(uw::good(mag.initialize()));
    uw::Vec3i vector;
    REQUIRE(uw::good(mag.sample(vector, fresh)) && fresh && vector.z == 3);
    magbus.bad_id = true;
    REQUIRE(mag.initialize() == uw::Status::wrong_device);
    std::puts("PASS LIS2MDL initialization, data-ready read and wrong-device rejection");
    FakeClock c;
    FakeNor nor(c, 4096);
    uw::Recorder recorder(nor, c, 4096);
    REQUIRE(uw::good(recorder.recover()));
    REQUIRE(uw::good(recorder.start(nullptr, 0)));
    for (unsigned i = 0; i < 266; ++i)
        REQUIRE(recorder.append({}));
    recorder.stop();
    for (unsigned i = 0; i < 1000 && recorder.busy(); ++i) {
        c.now += 3000;
        REQUIRE(uw::good(recorder.poll()));
    }
    REQUIRE(!recorder.busy() && recorder.end_address() == 4096);
    REQUIRE(recorder.start(nullptr, 0) == uw::Status::full);
    std::puts("PASS final-sector capacity boundary and no wraparound overwrite");
    return 5;
}
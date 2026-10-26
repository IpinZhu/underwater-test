#include "fakes.hpp"
#include "uw/bmi088.hpp"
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
struct FifoSpi : uw::SpiDevice {
    bool accel;
    explicit FifoSpi(bool a) : accel(a) {}
    uw::Status exchange(const std::uint8_t *tx, std::uint8_t *rx, std::size_t n) override {
        std::fill_n(rx, n, 0);
        const unsigned offset = accel ? 2 : 1;
        if (accel && tx[0] == 0xa4)
            rx[2] = 14;
        else if (!accel && tx[0] == 0x8e)
            rx[1] = 2;
        else if ((accel && tx[0] == 0xa6) || (!accel && tx[0] == 0xbf)) {
            unsigned p = offset;
            for (unsigned i = 0; i < 2; ++i) {
                if (accel)
                    rx[p++] = 0x84;
                uw::put16(rx + p, i + 1);
                uw::put16(rx + p + 2, -2);
                uw::put16(rx + p + 4, 300);
                p += 6;
            }
        } else
            return uw::Status::io;
        return uw::Status::ok;
    }
};
} // namespace
unsigned extra_sensor_tests() {
    FakeClock clock;
    FifoSpi acc(true), gyro(false);
    uw::Bmi088 imu(acc, gyro, clock);
    uw::FifoBatch batch;
    REQUIRE(uw::good(imu.accel_fifo(batch)));
    REQUIRE(batch.count == 2 && batch.remaining == 0);
    REQUIRE(batch.samples[0].x == 1 && batch.samples[1].x == 2 && batch.samples[0].y == -2);
    REQUIRE(uw::good(imu.gyro_fifo(batch)));
    REQUIRE(batch.count == 2 && batch.samples[1].z == 300);
    std::puts("PASS BMI088 acceleration header parsing and gyro FIFO batches");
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
    return 4;
}
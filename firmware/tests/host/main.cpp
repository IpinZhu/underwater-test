#include "fakes.hpp"
#include "uw/ms5837.hpp"
#include "uw/recording.hpp"
#include "uw/w25q256.hpp"
#include "uw/console.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
namespace {
unsigned tests{};
void pass(const char *name) {
    std::printf("PASS %s\n", name);
    ++tests;
}
void drain(uw::Recorder &recorder, FakeClock &clock) {
    for (unsigned i = 0; i < 1000 && recorder.busy(); ++i) {
        clock.now += 2500;
        CHECK(uw::good(recorder.poll()));
    }
    CHECK(!recorder.busy());
}
void test_core() {
    const auto *text = reinterpret_cast<const std::uint8_t *>("123456789");
    CHECK(uw::crc32(text, 9) == 0xcbf43926);
    CHECK(uw::due(0x10, 0xfffffff0));
    CHECK(!uw::due(0xfffffff0, 0x10));
    uw::Ring<int, 3> ring;
    int v{};
    CHECK(ring.push(1) && ring.push(2) && ring.push(3) && !ring.push(4));
    CHECK(ring.pop(v) && v == 1);
    CHECK(ring.push(4));
    CHECK(ring.pop(v) && v == 2);
    CHECK(ring.pop(v) && v == 3);
    CHECK(ring.pop(v) && v == 4);
    CHECK(!ring.pop(v));
    uw::AxisMap map{{-2, 1, 3}};
    CHECK(map.valid());
    const auto out = map.apply({1, 2, 3});
    CHECK(out.x == -2 && out.y == 1 && out.z == 3);
    CHECK(!uw::AxisMap({{1, 1, 3}}).valid());
    pass("CRC32, ring overflow/wrap, timer wrap, explicit axis transform");
}
void test_pressure() {
    // Official TE Connectivity MS5837-02BA01 datasheet calculation example.
    const std::array<std::uint16_t, 8> ds{0, 46372, 43981, 29059, 27842, 31553, 28165, 0};
    uw::PressureSample out;
    CHECK(uw::good(uw::Ms5837::compensate(ds, 6465444, 8077636, out)));
    CHECK(out.temperature_centi_c == 2000);
    CHECK(out.pressure_pa == 110002);

    std::array<std::uint16_t, 8> c{0, 32768, 16384, 16000, 12000, 30000, 28000, 0};
    CHECK(uw::good(uw::Ms5837::compensate(c, 4194304, 7680000, out)));
    CHECK(out.temperature_centi_c == 2000);
    CHECK(out.pressure_pa == 65536);
    CHECK(std::fabs(uw::Ms5837::depth_m(111103, 101325) - 1.f) < 0.001f);
    CHECK(uw::Ms5837::compensate(c, 0, 7680000, out) == uw::Status::invalid);
    // Independent floating-point reference exercises low-temperature and >=20C branches.
    for (auto d2 : {6500000u, 7500000u, 8500000u}) {
        CHECK(uw::good(uw::Ms5837::compensate(c, 4194304, d2, out)));
        const long double dt = static_cast<long double>(d2) - c[5] * 256.L;
        const auto temp = 2000.L + dt * c[6] / 8388608.L;
        long double ti{}, oi{}, si{};
        if (temp < 2000) {
            const auto delta = temp - 2000;
            ti = 11 * dt * dt / 34359738368.L;
            oi = 31 * delta * delta / 8;
            si = 63 * delta * delta / 32;
        }
        const auto sens = c[1] * 65536.L + c[3] * dt / 128 - si;
        const auto off = c[2] * 131072.L + c[4] * dt / 64 - oi;
        const auto pa = (4194304.L * sens / 2097152 - off) / 32768;
        CHECK(std::fabs(pa - out.pressure_pa) < 5);
        CHECK(std::fabs(temp - ti - out.temperature_centi_c) < 2);
    }
    const auto crc = uw::Ms5837::crc4(c);
    c[0] |= crc << 12;
    CHECK(uw::Ms5837::crc4(c) == (c[0] >> 12));
    c[1] ^= 1;
    CHECK(uw::Ms5837::crc4(c) != (c[0] >> 12));
    pass("02BA01 units/temperature compensation, CRC4 corruption, depth");
}
void test_flash() {
    FakeClock clock;
    FakeSpi spi;
    uw::W25q256 flash(spi, clock);
    CHECK(uw::good(flash.initialize()));
    std::array<std::uint8_t, 256> data{};
    CHECK(uw::good(flash.read(0x01020304, data.data(), 4)));
    CHECK(spi.transactions.back()[0] == 0x13);
    CHECK(spi.transactions.back()[1] == 1 && spi.transactions.back()[2] == 2 &&
          spi.transactions.back()[3] == 3 && spi.transactions.back()[4] == 4);
    CHECK(uw::good(flash.program(0x01020000, data.data(), 256)));
    CHECK(spi.transactions.back()[0] == 0x12 && spi.transactions.back().size() == 261);
    CHECK(flash.program(255, data.data(), 2) == uw::Status::invalid);
    CHECK(flash.read(uw::W25q256::bytes - 1, data.data(), 2) == uw::Status::invalid);
    CHECK(flash.erase_sector(1) == uw::Status::invalid);
    CHECK(uw::good(flash.erase_sector(0x01000000)));
    CHECK(spi.transactions.back()[0] == 0x21);
    CHECK(flash.erase_block(4096) == uw::Status::invalid);
    CHECK(uw::good(flash.erase_block(0x01010000)));
    CHECK(spi.transactions.back()[0] == 0xdc && spi.transactions.back()[2] == 1);
    spi.busy = true;
    CHECK(flash.program(0, data.data(), 1) == uw::Status::busy);
    pass("Flash four-byte opcodes/address, page/capacity boundaries, busy");
}
void test_pages() {
    uw::Page p;
    p.initialize(1, 10, 2);
    p.seal(0, 0);
    CHECK(p.valid());
    p.bytes[20] ^= 1;
    CHECK(!p.valid());
    p.bytes.fill(0xff);
    CHECK(p.erased());
    const auto r = uw::Record::vector(uw::RecordType::gyro, 0x01020304, {-1, 2, -32768});
    CHECK(uw::get32(r.bytes.data() + 2) == 0x01020304 && uw::le_i16(r.bytes.data() + 6) == -1 &&
          uw::le_i16(r.bytes.data() + 10) == -32768);
    pass("Explicit record endian format and page CRC/torn-page rejection");
}
void test_recorder() {
    FakeClock clock;
    FakeNor nor(clock);
    uw::Recorder recorder(nor, clock, nor.capacity());
    CHECK(uw::good(recorder.recover()));
    const std::uint8_t meta[]{1, 2, 3};
    CHECK(uw::good(recorder.start(meta, 3)));
    for (unsigned i = 0; i < 100; ++i)
        CHECK(recorder.append(uw::Record::vector(uw::RecordType::acceleration, i * 625, {1, 2, 3})));
    recorder.stop();
    drain(recorder, clock);
    CHECK(recorder.committed_records() == 100);
    CHECK(recorder.end_address() == 8 * 256);
    uw::Recorder restarted(nor, clock, nor.capacity());
    CHECK(uw::good(restarted.recover()));
    CHECK(restarted.end_address() == recorder.end_address() && restarted.session() == 1);
    CHECK(uw::good(restarted.start(meta, 3)));
    restarted.stop();
    drain(restarted, clock);
    CHECK(restarted.session() == 2);
    pass("Async append, stop/drain, readback verification, reboot without erase");
}
void test_powerloss() {
    FakeClock clock;
    FakeNor nor(clock);
    uw::Recorder first(nor, clock, nor.capacity());
    CHECK(uw::good(first.recover()));
    CHECK(uw::good(first.start(nullptr, 0)));
    clock.now += 3000;
    CHECK(uw::good(first.poll()));
    // Simulate torn data page after a completely written session header.
    nor.bytes[256] = 'U';
    nor.bytes[257] = 'W';
    const auto snapshot = nor.bytes;
    uw::Recorder next(nor, clock, nor.capacity());
    CHECK(uw::good(next.recover()));
    CHECK(next.end_address() == 4096);
    CHECK(nor.bytes == snapshot);
    CHECK(uw::good(next.start(nullptr, 0)));
    next.stop();
    drain(next, clock);
    CHECK(nor.bytes[256] == 'U'); // Never overwrite the torn sector.
    pass("Power-loss recovery quarantines dirty sector, preserves existing bytes");
}
void test_failures() {
    FakeClock clock;
    FakeNor nor(clock);
    uw::Recorder r(nor, clock, nor.capacity());
    CHECK(uw::good(r.recover()));
    nor.corrupt_next = true;
    CHECK(uw::good(r.start(nullptr, 0)));
    clock.now += 3000;
    CHECK(r.poll() == uw::Status::corrupt);
    CHECK(!r.active());
    FakeNor nor2(clock);
    uw::Recorder r2(nor2, clock, nor2.capacity());
    CHECK(uw::good(r2.recover()));
    CHECK(uw::good(r2.start(nullptr, 0)));
    nor2.never_ready = true;
    clock.now += 20001;
    CHECK(r2.poll() == uw::Status::timeout);
    FakeNor nor3(clock);
    uw::Recorder r3(nor3, clock, nor3.capacity());
    CHECK(uw::good(r3.recover()));
    CHECK(uw::good(r3.start(nullptr, 0)));
    for (unsigned i = 0; i < 1024; ++i)
        CHECK(r3.append({}));
    CHECK(!r3.append({}) && r3.dropped() == 1);
    pass("Readback corruption, operation timeout, bounded queue overflow");
}
void test_console() {
    CHECK(uw::parse_command("erase YES").type == uw::CommandType::erase);
    CHECK(uw::parse_command("erase").type == uw::CommandType::invalid);
    CHECK(uw::parse_command("clear YES").type == uw::CommandType::clear);
    CHECK(uw::parse_command("clear").type == uw::CommandType::invalid);
    CHECK(uw::parse_command("clear yes").type == uw::CommandType::invalid);
    CHECK(uw::parse_command("sessions").type == uw::CommandType::sessions);
    CHECK(uw::parse_command("sessions 1").type == uw::CommandType::invalid);
    CHECK(uw::parse_command("dump 0x1000000 256").address == 0x1000000);
    CHECK(uw::parse_command("dump 4294967296 1").type == uw::CommandType::invalid);
    CHECK(uw::parse_command("dump 1 2 junk").type == uw::CommandType::invalid);
    uw::LineReader lines;
    for (unsigned i = 0; i < 100; ++i)
        CHECK(!lines.feed('a'));
    CHECK(!lines.feed('\n'));
    for (auto c : {'s', 't', 'o', 'p'})
        CHECK(!lines.feed(c));
    CHECK(lines.feed('\n') && std::strcmp(lines.line(), "stop") == 0);
    for (auto delimiter : {'\r', '\n'}) {
        CHECK(!lines.feed('s'));
        lines.discard_line();
        // Missing bytes must not turn a line into either "stop" or a valid suffix.
        for (auto c : {'t', 'o', 'p'})
            CHECK(!lines.feed(c));
        CHECK(!lines.feed(delimiter));
        lines.discard_line();
        for (auto c : {'s', 't', 'a', 'r', 't'})
            CHECK(!lines.feed(c));
        CHECK(!lines.feed(delimiter));
        CHECK(!lines.feed('\n'));
        for (auto c : {'s', 't', 'a', 't', 'u', 's'})
            CHECK(!lines.feed(c));
        CHECK(lines.feed('\n') && uw::parse_command(lines.line()).type == uw::CommandType::status);
    }
    pass("Command validation, numeric overflow, and truncated-line rejection");
}
void test_sessions_and_clear() {
    FakeClock clock;
    // 128 KiB + 4 KiB reserved config sector at limit = 131072.
    const std::uint32_t limit = 128u * 1024;
    FakeNor nor(clock, limit + 4096);
    std::fill_n(nor.bytes.data() + limit, 4096, 0x5a); // Sentinel config sector.
    const std::vector<std::uint8_t> saved_sector(nor.bytes.begin() + limit, nor.bytes.end());

    uw::Recorder rec(nor, clock, limit);
    CHECK(uw::good(rec.recover()));
    CHECK(rec.session_count() == 0 && !rec.sessions_truncated());

    // Clear when already empty succeeds immediately.
    std::uint32_t erase_bytes = 999;
    CHECK(uw::good(rec.start_clear(erase_bytes)) && erase_bytes == 0 && !rec.clearing());

    // Session 1: UWCFG001 (no UTC), 40 records.
    std::uint8_t meta1[64]{};
    std::memcpy(meta1, "UWCFG001", 8);
    CHECK(uw::good(rec.start(meta1, sizeof(meta1))));
    for (unsigned i = 0; i < 40; ++i)
        CHECK(rec.append(uw::Record::vector(uw::RecordType::acceleration, i * 1000, {1, 2, 3})));
    rec.stop();
    drain(rec, clock);

    // Session 2: UWCFG002 with valid UTC, 20 records.
    std::uint8_t meta2[64]{};
    std::memcpy(meta2, "UWCFG002", 8);
    const std::uint64_t utc = 1793059200000ull;
    uw::put32(meta2 + 52, static_cast<std::uint32_t>(utc));
    uw::put32(meta2 + 56, static_cast<std::uint32_t>(utc >> 32));
    meta2[60] = 1;
    CHECK(uw::good(rec.start(meta2, sizeof(meta2))));
    for (unsigned i = 0; i < 20; ++i)
        CHECK(rec.append(uw::Record::vector(uw::RecordType::gyro, i * 1000, {4, 5, 6})));
    rec.stop();
    drain(rec, clock);

    // Verify live session index.
    CHECK(rec.session_count() == 2 && !rec.sessions_truncated());
    CHECK(rec.session_info(0).id == 1 && rec.session_info(0).start == 0 &&
          rec.session_info(0).records == 40 && rec.session_info(0).complete &&
          !rec.session_info(0).utc_valid);
    CHECK(rec.session_info(1).id == 2 && rec.session_info(1).start == rec.session_info(0).end &&
          rec.session_info(1).end == rec.end_address() && rec.session_info(1).records == 20 &&
          rec.session_info(1).complete && rec.session_info(1).utc_valid &&
          rec.session_info(1).utc_ms == utc);

    // Reboot recovery must reproduce identical session index.
    uw::Recorder rebooted(nor, clock, limit);
    CHECK(uw::good(rebooted.recover()));
    CHECK(rebooted.session_count() == 2);
    CHECK(rebooted.session_info(0).start == rec.session_info(0).start &&
          rebooted.session_info(0).end == rec.session_info(0).end &&
          rebooted.session_info(0).records == 40 && !rebooted.session_info(0).utc_valid);
    CHECK(rebooted.session_info(1).start == rec.session_info(1).start &&
          rebooted.session_info(1).end == rec.session_info(1).end &&
          rebooted.session_info(1).records == 20 && rebooted.session_info(1).utc_valid &&
          rebooted.session_info(1).utc_ms == utc);

    // Add enough pages to cross 64 KiB boundary so clear exercises both 64 KiB blocks and 4 KiB sectors.
    CHECK(uw::good(rebooted.start(meta1, sizeof(meta1))));
    for (unsigned i = 0; i < 5500; ++i) {
        if (!rebooted.append(uw::Record::vector(uw::RecordType::acceleration, i * 1000, {7, 8, 9}))) {
            clock.now += 2500;
            CHECK(uw::good(rebooted.poll()));
            CHECK(rebooted.append(uw::Record::vector(uw::RecordType::acceleration, i * 1000, {7, 8, 9})));
        }
        if (i % 19 == 18) {
            clock.now += 2500;
            CHECK(uw::good(rebooted.poll()));
        }
    }
    rebooted.stop();
    drain(rebooted, clock);
    CHECK(rebooted.end_address() > 65536u && rebooted.session_count() == 3);

    // Start top-down clear; simulate power loss after first erase step and confirm recovery stays safe.
    CHECK(uw::good(rebooted.start_clear(erase_bytes)));
    CHECK(erase_bytes >= 69632u && rebooted.clearing() && rebooted.busy());
    CHECK(rebooted.end_address() == erase_bytes);
    clock.now += 5000;
    CHECK(rebooted.poll_clear() == uw::Status::busy); // First top sector finished, next launched.
    CHECK(rebooted.end_address() < erase_bytes);

    // Finish clearing the rest.
    for (unsigned i = 0; i < 200 && rebooted.clearing(); ++i) {
        clock.now += 5000;
        const auto s = rebooted.poll_clear();
        CHECK(s == uw::Status::busy || s == uw::Status::ok);
    }
    CHECK(!rebooted.clearing() && !rebooted.busy());
    CHECK(rebooted.end_address() == 0 && rebooted.session() == 0 && rebooted.session_count() == 0);
    // Reserved config sector MUST be completely untouched.
    CHECK(std::equal(saved_sector.begin(), saved_sector.end(), nor.bytes.begin() + limit));

    // Recording after clear starts cleanly from session 1, address 0.
    CHECK(uw::good(rebooted.start(meta2, sizeof(meta2))));
    rebooted.stop();
    drain(rebooted, clock);
    CHECK(rebooted.session() == 1 && rebooted.session_count() == 1 && rebooted.session_info(0).start == 0);

    // Clear also works after hitting Status::full.
    FakeNor small_nor(clock, 8192);
    uw::Recorder full_rec(small_nor, clock, 4096);
    CHECK(uw::good(full_rec.recover()));
    CHECK(uw::good(full_rec.start(meta1, sizeof(meta1))));
    bool hit_full = false;
    for (unsigned i = 0; i < 500 && !hit_full; ++i) {
        full_rec.append(uw::Record::vector(uw::RecordType::acceleration, i * 1000, {1, 2, 3}));
        clock.now += 2500;
        const auto s = full_rec.poll();
        if (s == uw::Status::full)
            hit_full = true;
    }
    CHECK(hit_full && full_rec.error() == uw::Status::full);
    CHECK(uw::good(full_rec.start_clear(erase_bytes)) && erase_bytes == 4096);
    clock.now += 5000;
    CHECK(uw::good(full_rec.poll_clear()));
    CHECK(full_rec.end_address() == 0 && uw::good(full_rec.error()));
    pass("Session indexing, top-down log clear preserving config sector, and full-flash clear");
}
} // namespace
unsigned extra_sensor_tests();
unsigned settings_tests();
unsigned utc_tests();
int main() {
    test_core();
    test_pressure();
    test_flash();
    test_pages();
    test_recorder();
    test_powerloss();
    test_failures();
    test_console();
    test_sessions_and_clear();
    tests += extra_sensor_tests();
    tests += settings_tests();
    tests += utc_tests();
    std::printf("%u test groups passed\n", tests);
    return 0;
}
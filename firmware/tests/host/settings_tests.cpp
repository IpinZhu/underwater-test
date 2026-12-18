#include "fakes.hpp"
#include "uw/console.hpp"
#include "uw/settings.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
namespace {
struct ControlledNor final : uw::NorStorage {
    FakeNor nor;
    bool read_error{}, ready_error{}, erase_error{}, fail_after_erase{}, hang_program{};
    unsigned erases{};
    explicit ControlledNor(FakeClock &clock) : nor(clock, 8192) {}
    std::uint32_t capacity() const override { return nor.capacity(); }
    uw::Status ready(bool &idle) override {
        return ready_error ? uw::Status::io : nor.ready(idle);
    }
    uw::Status read(std::uint32_t address, std::uint8_t *out, std::size_t size) override {
        return read_error ? uw::Status::io : nor.read(address, out, size);
    }
    uw::Status program(std::uint32_t address, const std::uint8_t *data, std::size_t size) override {
        const auto status = nor.program(address, data, size);
        if (uw::good(status) && hang_program)
            nor.never_ready = true;
        return status;
    }
    uw::Status erase_sector(std::uint32_t address) override {
        if (erase_error)
            return uw::Status::io;
        ++erases;
        if (fail_after_erase)
            nor.fail_next = true;
        return nor.erase_sector(address);
    }
    uw::Status erase_block(std::uint32_t address) override {
        if (erase_error)
            return uw::Status::io;
        ++erases;
        if (fail_after_erase)
            nor.fail_next = true;
        return nor.erase_block(address);
    }
    uw::Status erase_all() override { return nor.erase_all(); }
};
void test_settings_bounds() {
    uw::Settings s;
    CHECK(s.valid() && s.duration_us() == 600000000u);
    for (auto duration : {1u, 600u}) {
        s.duration_s = duration;
        CHECK(s.valid() && s.duration_us() == duration * 1000000u);
    }
    for (auto duration : {0u, 601u, 0xffffffffu}) {
        s.duration_s = duration;
        CHECK(!s.valid());
    }
    s.duration_s = 600;
    for (auto pressure : {30000u, 200000u}) {
        s.surface_pa = pressure;
        CHECK(s.valid());
    }
    for (auto pressure : {0u, 29999u, 200001u, 0xffffffffu}) {
        s.surface_pa = pressure;
        CHECK(!s.valid());
    }
    CHECK(uw::parse_command("info").type == uw::CommandType::info);
    CHECK(uw::parse_command("config").type == uw::CommandType::config);
    CHECK(uw::parse_command("config save").type == uw::CommandType::config_save);
    const auto command = uw::parse_command("config set 600 1 101325");
    CHECK(command.type == uw::CommandType::config_set && command.duration_s == 600 &&
          command.autostart == 1 && command.surface_pa == 101325);
    CHECK(uw::parse_command("config set 1 0 30000").type == uw::CommandType::config_set);
    CHECK(uw::parse_command("config set 600 1 200000").type == uw::CommandType::config_set);
    for (const auto *bad : {"config set", "config set 600 1", "config set 0 1 101325",
                            "config set 601 1 101325", "config set -1 1 101325", "config set 1 2 101325",
                            "config set 1 0 29999", "config set 1 0 200001", "config set 1 0 4294967296",
                            "config set 1 0 101325 extra", "config save YES", "config set 1 0 101325 1"})
        CHECK(uw::parse_command(bad).type == uw::CommandType::invalid);
    uw::LineReader reader;
    const auto *prefix = "config set 600 1 101325";
    for (auto p = prefix; *p; ++p)
        CHECK(!reader.feed(*p));
    for (unsigned i = 0; i < 96; ++i)
        CHECK(!reader.feed(' '));
    CHECK(!reader.feed('\n'));
    std::puts("PASS settings ranges, runtime duration and configuration command boundaries");
}
void test_settings_recovery() {
    FakeClock clock;
    ControlledNor storage(clock);
    uw::SettingsStore store(storage, clock, 4096);
    uw::Settings defaults{7, true, 100000};
    CHECK(uw::good(store.recover(defaults)) && defaults.duration_s == 7 && defaults.autostart);
    CHECK(!store.has_saved() && !store.persisted(defaults));
    const uw::Settings first{120, true, 102000};
    CHECK(uw::good(store.save(first)) && store.persisted(first));
    const auto unchanged = storage.nor.bytes;
    CHECK(uw::good(store.save(first)) && storage.nor.bytes == unchanged);
    uw::Settings second{15, false, 101000};
    CHECK(!store.persisted(second) && uw::good(store.save(second)));
    uw::SettingsStore reboot(storage, clock, 4096);
    uw::Settings loaded{};
    CHECK(uw::good(reboot.recover(loaded)) && loaded == second && reboot.persisted(second));
    storage.nor.bytes[4096 + 256 + 40] ^= 1;
    CHECK(uw::good(reboot.recover(loaded)) && loaded == first);
    std::copy_n(storage.nor.bytes.data() + 4096, 140, storage.nor.bytes.data() + 4096 + 512);
    CHECK(uw::good(reboot.recover(loaded)) && loaded == first);
    const uw::Settings third{25, false, 103000};
    CHECK(uw::good(reboot.save(third)));
    CHECK(storage.nor.bytes[4096 + 768] == 'U');
    CHECK(storage.nor.bytes[4096 + 512 + 140] == 0xff);
    CHECK(uw::good(reboot.recover(loaded)) && loaded == third);
    storage.nor.bytes[4096 + 768 + 12] = 2;
    uw::put32(storage.nor.bytes.data() + 4096 + 768 + 248,
              uw::crc32(storage.nor.bytes.data() + 4096 + 768, 248));
    CHECK(uw::good(reboot.recover(loaded)) && loaded == first);
    std::puts("PASS settings reboot, idempotent save, CRC/torn-page recovery and semantic validation");
}
void test_settings_failures() {
    FakeClock clock;
    ControlledNor storage(clock);
    uw::SettingsStore store(storage, clock, 4096);
    uw::Settings settings{};
    storage.read_error = true;
    CHECK(store.recover(settings) == uw::Status::io && !store.has_saved());
    CHECK(store.save(settings) == uw::Status::io);
    storage.read_error = false;
    CHECK(store.save({0, false, 101325}) == uw::Status::invalid);
    storage.nor.fail_next = true;
    CHECK(store.save(settings) == uw::Status::io && !store.persisted(settings));
    storage.nor.corrupt_next = true;
    CHECK(store.save(settings) == uw::Status::corrupt && !store.persisted(settings));
    CHECK(uw::good(store.save(settings)) && store.persisted(settings));
    const auto old = settings;
    settings.duration_s = 20;
    storage.ready_error = true;
    CHECK(store.save(settings) == uw::Status::io && !store.persisted(settings));
    storage.ready_error = false;
    clock.now += 3000;
    CHECK(uw::good(store.recover(settings)) && settings.duration_s == 20);
    CHECK(store.has_saved() && !store.persisted(old));
    settings.duration_s = 21;
    storage.nor.never_ready = true;
    CHECK(store.save(settings) == uw::Status::busy);
    storage.nor.never_ready = false;
    storage.hang_program = true;
    const auto begin = clock.now;
    CHECK(store.save(settings) == uw::Status::timeout && clock.now - begin == 20000u);
    storage.hang_program = false;
    storage.nor.never_ready = false;
    CHECK(uw::good(store.recover(settings)) && store.has_saved());
    uw::SettingsStore bad_alignment(storage, clock, 1), bad_capacity(storage, clock, 8192);
    CHECK(bad_alignment.recover(settings) == uw::Status::invalid);
    CHECK(bad_capacity.recover(settings) == uw::Status::invalid);
    std::puts("PASS settings I/O, write/readback failures, unavailable storage and sector bounds");
}
void test_settings_rollover() {
    FakeClock clock;
    ControlledNor storage(clock);
    std::fill_n(storage.nor.bytes.data(), 4096, 0x5a);
    const auto experiment = std::vector<std::uint8_t>(storage.nor.bytes.begin(), storage.nor.bytes.begin() + 4096);
    uw::SettingsStore store(storage, clock, 4096);
    uw::Settings settings{};
    for (unsigned i = 1; i <= 16; ++i) {
        settings.duration_s = i;
        CHECK(uw::good(store.save(settings)));
    }
    CHECK(storage.erases == 0);
    settings.duration_s = 17;
    storage.erase_error = true;
    CHECK(store.save(settings) == uw::Status::io && !store.persisted(settings));
    storage.erase_error = false;
    CHECK(uw::good(store.save(settings)) && storage.erases == 1 && store.persisted(settings));
    CHECK(std::equal(experiment.begin(), experiment.end(), storage.nor.bytes.begin()));
    uw::Settings loaded{};
    CHECK(uw::good(store.recover(loaded)) && loaded == settings);
    for (unsigned i = 18; i <= 32; ++i) {
        settings.duration_s = i;
        CHECK(uw::good(store.save(settings)));
    }
    settings.duration_s = 33;
    storage.fail_after_erase = true;
    CHECK(store.save(settings) == uw::Status::io);
    uw::SettingsStore reboot(storage, clock, 4096);
    loaded = {};
    CHECK(uw::good(reboot.recover(loaded)) && loaded == uw::Settings{} && !reboot.has_saved());
    CHECK(std::equal(experiment.begin(), experiment.end(), storage.nor.bytes.begin()));
    CHECK(uw::good(storage.erase_all()));
    clock.now += 3000;
    loaded = {};
    CHECK(uw::good(reboot.recover(loaded)) && !reboot.has_saved());
    std::puts("PASS full-sector rollover, interrupted rollover defaults, erase reset and log preservation");
}
} // namespace
unsigned settings_tests() {
    test_settings_bounds();
    test_settings_recovery();
    test_settings_failures();
    test_settings_rollover();
    return 4;
}

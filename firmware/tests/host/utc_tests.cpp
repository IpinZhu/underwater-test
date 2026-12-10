#include "fakes.hpp"
#include "uw/console.hpp"
#include "uw/utc.hpp"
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
struct FakeRtc final : uw::RtcPort {
    uw::UtcCalendar date{};
    std::uint16_t ticks{};
    std::uint16_t set_ticks{};
    bool available{true};
    bool set(const uw::UtcCalendar &calendar) override {
        if (!available)
            return false;
        date = calendar;
        ticks = set_ticks;
        return true;
    }
    bool read(uw::UtcCalendar &calendar, std::uint16_t &elapsed_ticks) override {
        if (!available)
            return false;
        calendar = date;
        elapsed_ticks = ticks;
        return true;
    }
};
std::uint64_t le64(const std::uint8_t *p) {
    std::uint64_t value{};
    for (unsigned i = 0; i < 8; ++i)
        value |= std::uint64_t(p[i]) << (i * 8);
    return value;
}
void test_calendar() {
    uw::UtcCalendar date{};
    for (auto epoch : std::array<std::uint64_t, 4>{uw::utc_min_ms, 1709164799999, 1709251200000, 4102444799999}) {
        CHECK(uw::utc_to_calendar(epoch, date));
        std::uint64_t seconds{};
        CHECK(uw::utc_from_calendar(date, seconds));
        CHECK(seconds == epoch / 1000);
    }
    CHECK(!uw::utc_to_calendar(uw::utc_min_ms - 1, date));
    CHECK(!uw::utc_to_calendar(uw::utc_max_ms, date));
    std::uint64_t seconds{};
    CHECK(!uw::utc_from_calendar({2023, 2, 29, 0, 0, 0}, seconds));
    CHECK(uw::utc_from_calendar({2024, 2, 29, 23, 59, 59}, seconds) && seconds == 1709251199ull);
    CHECK(!uw::utc_from_calendar({2100, 1, 1, 0, 0, 0}, seconds));
    CHECK(!uw::utc_from_calendar({2019, 12, 31, 23, 59, 59}, seconds));
    CHECK(!uw::utc_from_calendar({2024, 13, 1, 0, 0, 0}, seconds));
    std::puts("PASS UTC Gregorian leap days, epoch boundaries and calendar validation");
}
void test_command() {
    CHECK(uw::parse_command("time").type == uw::CommandType::time);
    const auto command = uw::parse_command("time set 1709251199800");
    CHECK(command.type == uw::CommandType::time_set && command.utc_ms == 1709251199800ull);
    CHECK(uw::parse_command("time set 1577836800000").type == uw::CommandType::time_set);
    CHECK(uw::parse_command("time set 4102444799999").type == uw::CommandType::time_set);
    for (const auto *bad : {"time set", "time set 0", "time set 1577836799999", "time set 4102444800000",
                            "time set 18446744073709551615", "time set 999999999999999999999999999",
                            "time set +1709251199800", "time set 0x11223344", "time set 1709251199800 extra",
                            "time set 1709251199800 ", "time set -1709251199800"})
        CHECK(uw::parse_command(bad).type == uw::CommandType::invalid);
    std::puts("PASS UTC serial command bounds, decimal-only input and strict termination");
}
void test_rtc_and_anchor() {
    FakeRtc rtc;
    FakeClock clock;
    uw::UtcClock utc(rtc, clock);
    std::uint64_t now{42};
    CHECK(!utc.read(now) && now == 0);
    std::uint8_t metadata[64]{};
    std::memcpy(metadata, "UWCFG002", 8);
    utc.anchor(metadata, 0);
    CHECK(metadata[60] == 0 && le64(metadata + 52) == 0);
    CHECK(utc.set(1709251199800ull));
    CHECK(utc.read(now) && now == 1709251199800ull);
    rtc.ticks = 50;
    CHECK(utc.read(now) && now == 1709251200000ull);
    rtc.date = {2024, 3, 1, 0, 0, 0};
    rtc.ticks = 0;
    CHECK(utc.read(now) && now == 1709251200800ull);
    clock.now = 4000000;
    utc.anchor(metadata, 3999000);
    CHECK(le64(metadata + 52) == now - 1 && metadata[60] == 1);
    CHECK(metadata[48] == 0 && metadata[51] == 0 && metadata[61] == 0 && metadata[63] == 0);
    rtc.available = false;
    CHECK(!utc.read(now) && !utc.valid() && now == 0);
    rtc.available = true;
    CHECK(!utc.read(now));
    CHECK(!utc.set(uw::utc_max_ms));
    rtc.available = false;
    CHECK(!utc.set(1709251199800ull) && !utc.valid());
    FakeRtc phase_rtc;
    phase_rtc.set_ticks = 200;
    uw::UtcClock phase_utc(phase_rtc, clock);
    CHECK(phase_utc.set(1709251199800ull) && phase_utc.read(now) && now == 1709251199800ull);
    phase_rtc.ticks = 249;
    CHECK(phase_utc.read(now) && now == 1709251199996ull);
    phase_rtc.date = {2024, 3, 1, 0, 0, 0};
    phase_rtc.ticks = 0;
    CHECK(phase_utc.read(now) && now == 1709251200000ull);
    std::puts("PASS RTC validity resets, millisecond phase across midnight and session UTC anchor");
}
} // namespace
unsigned utc_tests() {
    test_calendar();
    test_command();
    test_rtc_and_anchor();
    return 3;
}

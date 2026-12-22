/**
 * @file application.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "application.hpp"
#include "config.hpp"
#include <cstdio>
namespace uw {
namespace {
Settings default_settings() {
    Settings settings{};
#ifdef UW_AUTOSTART
    settings.autostart = true;
#endif
    return settings;
}
void append_u64(char *out, std::size_t capacity, std::uint64_t value) {
    char digits[20]{};
    unsigned count{};
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof(digits));
    const auto length = std::strlen(out);
    for (unsigned i = 0; i < count && length + i + 1 < capacity; ++i)
        out[length + i] = digits[count - 1 - i];
}
void finish_line(char *out, std::size_t capacity) {
    const auto length = std::strlen(out);
    if (length + 2 < capacity) {
        out[length] = '\r';
        out[length + 1] = '\n';
        out[length + 2] = 0;
    }
}
} // namespace
bool Application::settings_ready() const {
    return !recorder_.busy() && !erasing_ && !clearing_logs_ && !dump_left_ && !sessions_streaming_ &&
           good(flash_status_) && good(settings_status_);
}
void Application::report_settings() {
    if (!good(settings_status_)) {
        text("ERR configuration unavailable; reboot to recover\r\n");
        return;
    }
    char out[128]{};
    std::snprintf(out, sizeof(out), "UWCONFIG 1 duration_s=%lu autostart=%u surface_pa=%lu persisted=%u\r\n",
                  static_cast<unsigned long>(settings_.duration_s), unsigned(settings_.autostart),
                  static_cast<unsigned long>(settings_.surface_pa), unsigned(settings_store_.persisted(settings_)));
    text(out);
}
void Application::report_time() {
    std::uint64_t epoch_ms{};
    const bool valid = utc_.read(epoch_ms);
    char out[96]{};
    std::snprintf(out, sizeof(out), "UWTIME 1 valid=%u utc_ms=", unsigned(valid));
    append_u64(out, sizeof(out), epoch_ms);
    finish_line(out, sizeof(out));
    text(out);
}
void Application::report() {
    char out[384]{};
    const auto e = board::imu_edge();
    std::snprintf(
        out, sizeof(out),
        "state=%s session=%lu end=%lu committed=%lu queued=%lu dropped=%lu fifo_loss=%lu io_errors=%lu "
        "acc=%lu gyro=%lu mag=%lu irq_acc=%lu irq_gyro=%lu supply_mv=%u error=%u\r\n",
        (erasing_ || recorder_.clearing()) ? "erasing"
        : recorder_.active()               ? "recording/draining"
                                           : "idle",
        static_cast<unsigned long>(recorder_.session()), static_cast<unsigned long>(recorder_.end_address()),
        static_cast<unsigned long>(recorder_.committed_records()),
        static_cast<unsigned long>(recorder_.queued()), static_cast<unsigned long>(recorder_.dropped()),
        static_cast<unsigned long>(fifo_losses_), static_cast<unsigned long>(io_errors_),
        static_cast<unsigned long>(acc_samples_), static_cast<unsigned long>(gyr_samples_),
        static_cast<unsigned long>(mag_samples_), static_cast<unsigned long>(e.count),
        static_cast<unsigned long>(e.count), board::supply_mv(), unsigned(recorder_.error()));
    text(out);
}
void Application::start() {
#ifdef UW_HARDWARE_TEST
    text("ERR hardware-test build cannot record\r\n");
    return;
#endif
    if (erasing_ || clearing_logs_ || dump_left_ || sessions_streaming_ || recorder_.busy()) {
        text("ERR busy\r\n");
        return;
    }
    if (!good(imu_status_) || !good(mag_status_) || !good(pressure_status_) || !good(flash_status_) ||
        !good(settings_status_)) {
        text("ERR sensor/storage initialization; use sensors\r\n");
        return;
    }
    if (board::supply_mv() < 3200) {
        text("ERR supply below 3200mV\r\n");
        return;
    }
    session_start_ = clock_.micros();
    const auto s = imu_.reset_fifo();
    if (!good(s)) {
        text("ERR FIFO reset\r\n");
        return;
    }
    imu_start_edge_ = board::imu_edge().count;
    // Metadata v2: v1 fields plus a session-start UTC anchor at offsets 52..60.
    std::uint8_t metadata[64]{};
    std::memcpy(metadata, "UWCFG002", 8);
    put16(metadata + 8, Icm42688::odr_hz);
    put16(metadata + 10, Icm42688::odr_hz);
    put16(metadata + 12, 100);
    put16(metadata + 14, 50);
    put16(metadata + 16, Icm42688::accel_range_g);
    put16(metadata + 18, Icm42688::gyro_range_dps);
    put32(metadata + 20, settings_.surface_pa);
    put32(metadata + 24, session_start_);
    const auto &c = pressure_.coefficients();
    for (unsigned i = 0; i < 8; ++i)
        put16(metadata + 28 + 2 * i, c[i]);
    metadata[44] = 0;           // 0 = unverified/native axes, never silently assert a board transform.
    put32(metadata + 48, 2000); // nominal voltage divider ratio in permille
    utc_.anchor(metadata, session_start_);
    if (!good(recorder_.start(metadata, sizeof(metadata)))) {
        text("ERR recorder start; inspect status\r\n");
        return;
    }
    acc_samples_ = gyr_samples_ = mag_samples_ = fifo_losses_ = io_errors_ = 0;
    next_fifo_ = next_mag_ = next_voltage_ = clock_.micros();
    fault_reported_ = false;
    recording_was_active_ = true;
    text("OK recording; send stop and wait for STOPPED before applying magnet\r\n");
}
void Application::command(const Command &cmd) {
    if (dump_left_ || sessions_streaming_)
        return; // Do not interleave text with binary or multi-line stream.
    switch (cmd.type) {
    case CommandType::help:
        text("help | info | time | time set <utc_ms> | status | sessions | sensors | zero | start | stop | "
             "config | config set <duration_s> <autostart> <surface_pa> | config save | "
             "dump <address> <bytes> | clear YES | erase YES | flash_test YES\r\n");
        break;
    case CommandType::info: {
        char out[64]{};
        std::snprintf(out, sizeof(out), "UWREC 1 log_limit=%lu\r\n",
                      static_cast<unsigned long>(config::test_sector));
        text(out);
        break;
    }
    case CommandType::time:
        report_time();
        break;
    case CommandType::time_set:
        if (erasing_ || clearing_logs_ || recorder_.busy() || dump_left_ || sessions_streaming_)
            text("ERR time sync requires idle\r\n");
        else if (!utc_.set(cmd.utc_ms))
            text("ERR RTC unavailable or invalid UTC\r\n");
        else
            report_time();
        break;
    case CommandType::config:
        report_settings();
        break;
    case CommandType::config_set: {
        const Settings next{cmd.duration_s, cmd.autostart != 0, cmd.surface_pa};
        if (!settings_ready())
            text("ERR configuration requires idle/ready storage\r\n");
        else if (cmd.autostart > 1 || !next.valid())
            text("ERR configuration range\r\n");
        else {
            settings_ = next;
            report_settings();
        }
        break;
    }
    case CommandType::config_save:
        if (!settings_ready())
            text("ERR configuration requires idle/ready storage\r\n");
        else if (!good(settings_store_.save(settings_)))
            text("ERR configuration save/verify failed; retry or reboot\r\n");
        else
            report_settings();
        break;
    case CommandType::status:
        report();
        break;
    case CommandType::sessions:
        if (recorder_.busy() || erasing_ || clearing_logs_ || !good(flash_status_)) {
            text("ERR sessions requires idle/ready storage\r\n");
            break;
        }
        {
            char out[64]{};
            std::snprintf(out, sizeof(out), "UWSESSIONS 1 count=%lu truncated=%u\r\n",
                          static_cast<unsigned long>(recorder_.session_count()),
                          unsigned(recorder_.sessions_truncated()));
            text(out);
            if (!recorder_.session_count()) {
                text("UWSESSIONS END\r\n");
            } else {
                session_stream_index_ = 0;
                sessions_streaming_ = true;
            }
        }
        break;
    case CommandType::start:
        start();
        break;
    case CommandType::stop:
        recorder_.stop();
        text("OK stopping; wait for STOPPED\r\n");
        break;
    case CommandType::zero:
        if (!settings_ready() || !have_pressure_)
            text("ERR zero requires idle/ready storage and a fresh pressure sample\r\n");
        else if (pressure_sample_.pressure_pa < 30000 || pressure_sample_.pressure_pa > 200000)
            text("ERR surface pressure range 30000..200000 Pa\r\n");
        else {
            settings_.surface_pa = static_cast<std::uint32_t>(pressure_sample_.pressure_pa);
            text("OK surface pressure set\r\n");
        }
        break;
    case CommandType::sensors: {
        char out[256]{};
        Vec3i a{}, g{}, m{};
        bool fresh{};
        ImuSample imu_sample{};
        const auto imu_read = good(imu_status_) ? imu_.sample(imu_sample) : imu_status_;
        a = imu_sample.accel;
        g = imu_sample.gyro;
        const auto as = good(imu_read) && !imu_sample.accel_valid ? Status::not_ready : imu_read;
        const auto gs = good(imu_read) && !imu_sample.gyro_valid ? Status::not_ready : imu_read;
        const auto ms = mag_.sample(m, fresh);
        std::snprintf(out, sizeof(out),
                      "init imu=%u mag=%u pressure=%u flash=%u; read=%u/%u/%u acc=%d,%d,%d gyro=%d,%d,%d "
                      "mag=%d,%d,%d fresh=%u pressure_pa=%ld temp_centi=%ld\r\n",
                      unsigned(imu_status_), unsigned(mag_status_), unsigned(pressure_status_),
                      unsigned(flash_status_), unsigned(as), unsigned(gs), unsigned(ms), a.x, a.y, a.z, g.x,
                      g.y, g.z, m.x, m.y, m.z, unsigned(fresh),
                      static_cast<long>(pressure_sample_.pressure_pa),
                      static_cast<long>(pressure_sample_.temperature_centi_c));
        text(out);
        break;
    }
    case CommandType::clear:
        if (recorder_.busy() || erasing_ || clearing_logs_ || !good(flash_status_)) {
            text("ERR busy/not ready\r\n");
            break;
        }
        {
            std::uint32_t bytes{};
            const auto s = recorder_.start_clear(bytes);
            if (!good(s)) {
                text("ERR clear command\r\n");
                break;
            }
            clearing_logs_ = recorder_.clearing();
            char out[64]{};
            std::snprintf(out, sizeof(out), "UWCLEAR 1 bytes=%lu\r\n", static_cast<unsigned long>(bytes));
            text(out);
        }
        break;
    case CommandType::erase:
        if (recorder_.busy() || erasing_ || clearing_logs_ || !good(flash_status_)) {
            text("ERR busy/not ready\r\n");
            break;
        }
        if (!good(flash_.erase_all())) {
            text("ERR erase command\r\n");
            break;
        }
        erasing_ = true;
        erase_deadline_ = clock_.micros() + 600000000u;
        text("ERASING all Flash, including old experiments; keep power connected\r\n");
        break;
    case CommandType::dump:
        if (recorder_.busy() || erasing_ || clearing_logs_ || !good(flash_status_) ||
            cmd.address >= config::test_sector || cmd.size > config::test_sector - cmd.address) {
            text("ERR dump range/busy\r\n");
            break;
        }
        {
            char out[64]{};
            std::snprintf(out, sizeof(out), "UWDUMP %lu %lu\r\n", static_cast<unsigned long>(cmd.address),
                          static_cast<unsigned long>(cmd.size));
            text(out);
            dump_address_ = cmd.address;
            dump_left_ = cmd.size;
        }
        break;
    case CommandType::flash_test: {
        Settings saved{};
        if (!settings_ready() || !good(settings_store_.recover(saved)))
            text("ERR busy/not ready\r\n");
        else if (settings_store_.has_saved())
            text("ERR reserved sector contains saved configuration; flash test refused\r\n");
        else
            flash_test();
        break;
    }
    default:
        text("ERR unknown command; use help\r\n");
        break;
    }
}
void Application::sample(std::uint32_t now) {
    if (!erasing_ && !clearing_logs_ && good(pressure_status_)) {
        bool fresh{};
        const auto s = pressure_.poll(pressure_sample_, fresh);
        if (!good(s))
            ++io_errors_;
        if (fresh) {
            have_pressure_ = true;
            if (recorder_.active())
                recorder_.append(Record::pressure(pressure_sample_.timestamp_us - session_start_,
                                                  pressure_sample_.d1, pressure_sample_.d2));
        }
    }
    if (!recorder_.active())
        return;
    if (now - session_start_ >= settings_.duration_us())
        recorder_.stop();
    if (due(now, next_fifo_)) {
        next_fifo_ = now + config::fifo_poll_us;
        // Pair the count with INT1 on both sides of the SPI transaction. Retry once if a
        // DRDY arrives during the snapshot, then fall back to the count's host read time.
        std::uint16_t bytes{};
        auto before = board::imu_edge();
        auto status = imu_.fifo_count(bytes);
        auto after = board::imu_edge();
        if (good(status) && before.count != after.count) {
            before = after;
            status = imu_.fifo_count(bytes);
            after = board::imu_edge();
        }
        const auto count_read_time = clock_.micros();
        const auto anchor = before.count == after.count && after.count != imu_start_edge_ &&
                                    ImuBatch::edge_is_recent(after.time, count_read_time)
                                ? after.time : count_read_time;
        ImuBatch batch;
        if (good(status))
            status = imu_.read_fifo(bytes, batch);
        fifo_losses_ += batch.lost;
        if (!good(status))
            ++io_errors_;
        for (unsigned i = 0; i < batch.count; ++i) {
            const auto t = batch.time_at(anchor, i);
            if (!due(t, session_start_))
                continue;
            const auto flags = native_axes | estimated_time | (batch.lost ? overflow : 0);
            const auto &sample = batch.samples[i];
            if (sample.accel_valid) {
                recorder_.append(Record::vector(RecordType::acceleration, t - session_start_, sample.accel, flags));
                ++acc_samples_;
            }
            if (sample.gyro_valid) {
                recorder_.append(Record::vector(RecordType::gyro, t - session_start_, sample.gyro, flags));
                ++gyr_samples_;
            }
        }
    }
    if (due(now, next_mag_)) {
        next_mag_ = now + 10000;
        Vec3i v{};
        bool fresh{};
        const auto s = mag_.sample(v, fresh);
        if (!good(s))
            ++io_errors_;
        if (fresh) {
            recorder_.append(Record::vector(RecordType::magnetic, clock_.micros() - session_start_, v,
                                            native_axes | estimated_time));
            ++mag_samples_;
        }
    }
    if (due(now, next_voltage_)) {
        next_voltage_ = now + 1000000;
        const auto mv = board::supply_mv();
        recorder_.append(Record::vector(RecordType::voltage, now - session_start_,
                                        {static_cast<std::int16_t>(mv), 0, 0}, 0));
        recorder_.append(Record::vector(
            RecordType::diagnostics, now - session_start_,
            {static_cast<std::int16_t>(fifo_losses_ > 32767 ? 32767 : fifo_losses_),
             static_cast<std::int16_t>(io_errors_ > 32767 ? 32767 : io_errors_),
             static_cast<std::int16_t>(recorder_.dropped() > 32767 ? 32767 : recorder_.dropped())},
            0));
        if (mv && mv < 3200)
            recorder_.stop();
    }
}
void Application::background() {
    if (erasing_) {
        bool idle{};
        const auto s = flash_.ready(idle);
        if (!good(s) || due(clock_.micros(), erase_deadline_)) {
            erasing_ = false;
            flash_status_ = Status::timeout;
            text("ERR erase failed/timed out\r\n");
        } else if (idle) {
            erasing_ = false;
            flash_status_ = recorder_.recover();
            settings_ = default_settings();
            settings_status_ = settings_store_.recover(settings_);
            if (!good(settings_status_))
                text("ERR configuration recovery after erase\r\n");
            text("ERASED\r\n");
        }
        return;
    }
    if (clearing_logs_) {
        const auto s = recorder_.poll_clear();
        if (s == Status::busy)
            return;
        clearing_logs_ = false;
        if (!good(s)) {
            flash_status_ = s;
            text("ERR clear failed/timed out\r\n");
        } else {
            text("CLEARED\r\n");
        }
        return;
    }
    while (sessions_streaming_ && serial_.available() >= 128) {
        if (session_stream_index_ < recorder_.session_count()) {
            const auto &info = recorder_.session_info(session_stream_index_++);
            char out[128]{};
            std::snprintf(out, sizeof(out),
                          "UWSESSION id=%lu start=%lu end=%lu records=%lu complete=%u utc_valid=%u utc_ms=",
                          static_cast<unsigned long>(info.id), static_cast<unsigned long>(info.start),
                          static_cast<unsigned long>(info.end), static_cast<unsigned long>(info.records),
                          unsigned(info.complete), unsigned(info.utc_valid));
            append_u64(out, sizeof(out), info.utc_valid ? info.utc_ms : 0u);
            finish_line(out, sizeof(out));
            text(out);
            serial_.poll();
        } else {
            text("UWSESSIONS END\r\n");
            sessions_streaming_ = false;
            serial_.poll();
        }
    }
    for (unsigned pages = 0; pages < 4 && dump_left_ && serial_.available() >= 256; ++pages) {
        std::uint8_t data[256]{};
        const auto n = dump_left_ > 256 ? 256 : dump_left_;
        const auto s = flash_.read(dump_address_, data, n);
        if (!good(s)) {
            dump_left_ = 0;
            return;
        } // Receiver detects a short/CRC-failed stream.
        if (!serial_.write(data, n))
            break;
        dump_address_ += n;
        dump_left_ -= n;
        serial_.poll();
    }
    const auto s = recorder_.poll();
    if (!good(s) && !fault_reported_) {
        fault_reported_ = true;
        text("ERR storage fault; recording stopped, inspect status; reboot to recover\r\n");
    }
    if (recording_was_active_ && !recorder_.busy()) {
        recording_was_active_ = false;
        text(good(recorder_.error()) ? "STOPPED: committed and verified; safe to apply magnet\r\n"
                                     : "STOPPED WITH ERROR\r\n");
    }
}
void Application::flash_test() {
    // Only this reserved last sector is erased. It is outside recorder address limits.
    const auto wait = [this](std::uint32_t timeout) {
        const auto begin = clock_.micros();
        bool ready{};
        do {
            if (!good(flash_.ready(ready)))
                return false;
            if (ready)
                return true;
            serial_.poll();
            clock_.delay_ms(1);
        } while (clock_.micros() - begin < timeout);
        return false;
    };
    if (!good(flash_.erase_sector(config::test_sector)) || !wait(2000000)) {
        text("FLASH TEST FAIL erase\r\n");
        return;
    }
    std::array<std::uint8_t, 256> tx{}, rx{};
    for (unsigned i = 0; i < tx.size(); ++i)
        tx[i] = static_cast<std::uint8_t>(i ^ 0xa5);
    if (!good(flash_.program(config::test_sector, tx.data(), tx.size())) || !wait(20000) ||
        !good(flash_.read(config::test_sector, rx.data(), rx.size())) || tx != rx)
        text("FLASH TEST FAIL readback\r\n");
    else
        text("FLASH TEST PASS (>16MiB four-byte address, full page); reserved last sector changed\r\n");
}
void Application::run() {
    board::initialize(config::uart_baud);
    text("\r\nUnderwater recorder v0.1; 460800 8N1; initialization may scan existing Flash\r\n");
    serial_.poll();
    flash_status_ = flash_.initialize();
    if (good(flash_status_)) {
        const auto s = recorder_.recover();
        // Full media is still available for dump/explicit erase.
        if (!good(s) && s != Status::full)
            flash_status_ = s;
    }
    settings_ = default_settings();
    if (good(flash_status_)) {
        settings_status_ = settings_store_.recover(settings_);
        if (!good(settings_status_))
            text("ERR configuration recovery; automatic recording disabled\r\n");
    }
    imu_status_ = imu_.initialize();
    mag_status_ = mag_.initialize();
    pressure_status_ = pressure_.initialize();
#ifdef UW_HARDWARE_TEST
    text("HARDWARE TEST MODE: start disabled; use sensors/status/flash_test YES\r\n");
#else
    text("READY: help / sensors / zero / start / stop; existing data is never auto-erased\r\n");
#endif
    if (good(settings_status_) && settings_.autostart)
        start();
    while (true) {
        serial_.poll();
        for (unsigned i = 0; i < 16; ++i) {
            char c{};
            const auto result = serial_.read_char(c);
            if (result == board::Serial::ReadResult::empty)
                break;
            if (result == board::Serial::ReadResult::gap)
                lines_.discard_line();
            else if (lines_.feed(c))
                command(parse_command(lines_.line()));
        }
        sample(clock_.micros());
        background();
    }
}
} // namespace uw
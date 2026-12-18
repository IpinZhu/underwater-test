/**
 * @file application.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include "config.hpp"
#include "uw_board.hpp"
#include "uw/icm42688.hpp"
#include "uw/lis2mdl.hpp"
#include "uw/ms5837.hpp"
#include "uw/w25q256.hpp"
#include "uw/recording.hpp"
#include "uw/console.hpp"
#include "uw/settings.hpp"
#include "uw/utc.hpp"
namespace uw {
class Application {
public:
    void run();

private:
    void command(const Command &cmd);
    void sample(std::uint32_t now);
    void background();
    void report();
    void report_settings();
    void report_time();
    bool settings_ready() const;
    void start();
    void flash_test();
    void text(const char *s) { serial_.write(s); }
    board::StmClock clock_;
    board::StmRtc rtc_;
    UtcClock utc_{rtc_, clock_};
    board::StmSpi imu_bus_{GPIOA, GPIO_PIN_4}, flash_bus_{GPIOB, GPIO_PIN_1};
    board::StmI2c mag_bus_{config::magnetometer_address}, pressure_bus_{config::pressure_address};
    Icm42688 imu_{imu_bus_, clock_};
    Lis2mdl mag_{mag_bus_, clock_};
    Ms5837 pressure_{pressure_bus_, clock_};
    W25q256 flash_{flash_bus_, clock_};
    Recorder recorder_{flash_, clock_, config::test_sector};
    SettingsStore settings_store_{flash_, clock_, config::test_sector};
    Settings settings_{};
    Status settings_status_{Status::not_ready};
    board::Serial serial_;
    LineReader lines_;
    PressureSample pressure_sample_{};
    Status imu_status_{Status::not_ready}, mag_status_{Status::not_ready},
        pressure_status_{Status::not_ready}, flash_status_{Status::not_ready};
    std::uint32_t next_fifo_{}, next_mag_{}, next_voltage_{}, session_start_{}, acc_samples_{},
        gyr_samples_{}, mag_samples_{}, fifo_losses_{}, io_errors_{}, imu_start_edge_{};
    std::uint32_t dump_address_{}, dump_left_{}, erase_deadline_{};
    std::size_t session_stream_index_{};
    bool erasing_{}, clearing_logs_{}, sessions_streaming_{}, have_pressure_{}, recording_was_active_{},
        fault_reported_{};
};
} // namespace uw
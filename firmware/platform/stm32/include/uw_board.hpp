/**
 * @file uw_board.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include "uw/ports.hpp"
#include "uw/utc.hpp"
extern "C" {
#include "main.h"
extern SPI_HandleTypeDef hspi1;
extern I2C_HandleTypeDef hi2c1;
extern UART_HandleTypeDef huart1;
extern ADC_HandleTypeDef hadc1;
extern RTC_HandleTypeDef hrtc;
void uw_generated_initialize(uint32_t uart_baud);
int uw_generated_rtc_initialize(void);
}
namespace uw::board {
void initialize(std::uint32_t uart_baud);
struct ImuEdge {
    std::uint32_t time, count;
};
ImuEdge imu_edge();
std::uint16_t supply_mv();
class StmClock final : public Clock {
public:
    std::uint32_t micros() const override;
    void delay_ms(std::uint32_t ms) override { HAL_Delay(ms); }
};
class StmRtc final : public RtcPort {
public:
    bool set(const UtcCalendar &date) override;
    bool read(UtcCalendar &date, std::uint16_t &ticks) override;
};
class StmSpi final : public SpiDevice {
public:
    StmSpi(GPIO_TypeDef *port, std::uint16_t pin) : port_(port), pin_(pin) {}
    Status exchange(const std::uint8_t *tx, std::uint8_t *rx, std::size_t n) override;

private:
    GPIO_TypeDef *port_;
    std::uint16_t pin_;
};
class StmI2c final : public I2cDevice {
public:
    explicit StmI2c(std::uint8_t address) : address_(std::uint16_t(address) << 1) {}
    Status write(const std::uint8_t *data, std::size_t n) override;
    Status read(std::uint8_t *data, std::size_t n) override;
    Status read_register(std::uint8_t reg, std::uint8_t *data, std::size_t n) override;

private:
    std::uint16_t address_;
};
class Serial {
public:
    enum class ReadResult { empty, byte, gap };
    ReadResult read_char(char &c);
    bool write(const std::uint8_t *data, std::size_t n);
    bool write(const char *s) { return write(reinterpret_cast<const std::uint8_t *>(s), std::strlen(s)); }
    void poll();
    std::size_t available() const;
};
} // namespace uw::board
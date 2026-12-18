/**
 * @file board.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
 
#include "uw_board.hpp"
#include <new>
namespace {
volatile std::uint32_t imu_time{}, imu_count{};
bool rtc_ready{};
uw::Ring<char, 256> rx_ring{};
std::uint8_t rx_byte{};
bool rx_gap{};
volatile std::uint32_t rx_uart_errors{}, rx_buffer_overruns{}; // Inspect in the debugger.
std::array<std::uint8_t, 2048> tx_ring{};
volatile std::uint32_t tx_head{}, tx_tail{}, tx_inflight{};
void mark_rx_gap() {
    rx_ring.clear();
    rx_gap = true;
}
uw::Status status(HAL_StatusTypeDef s) {
    return s == HAL_OK        ? uw::Status::ok
           : s == HAL_TIMEOUT ? uw::Status::timeout
           : s == HAL_BUSY    ? uw::Status::busy
                              : uw::Status::io;
}
} // namespace
extern "C" void uw_board_gpio_init(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    // Preload CS high BEFORE making pins outputs.
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_SET);
    GPIO_InitTypeDef gpio{};
    gpio.Pin = GPIO_PIN_4;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_1;
    HAL_GPIO_Init(GPIOB, &gpio);
    gpio.Pin = GPIO_PIN_0;
    gpio.Mode = GPIO_MODE_IT_RISING;
    gpio.Pull = GPIO_PULLDOWN;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_8;
    gpio.Mode = GPIO_MODE_INPUT;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_1;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_0;
    HAL_GPIO_Init(GPIOB, &gpio);
}
namespace uw::board {
void initialize(std::uint32_t uart_baud) {
    uw_generated_initialize(uart_baud);
    rtc_ready = uw_generated_rtc_initialize() != 0;
    __HAL_RCC_TIM2_CLK_ENABLE();
    TIM2->CR1 = 0;
    TIM2->PSC = HAL_RCC_GetPCLK1Freq() / 1000000u - 1;
    TIM2->ARR = 0xffffffffu;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CNT = 0;
    TIM2->CR1 = TIM_CR1_CEN;
    HAL_NVIC_SetPriority(EXTI0_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    HAL_NVIC_DisableIRQ(EXTI1_IRQn);
    HAL_NVIC_SetPriority(USART1_IRQn, 3, 0);
    if (HAL_UART_Receive_IT(&huart1, &rx_byte, 1) != HAL_OK)
        Error_Handler();
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}
std::uint32_t StmClock::micros() const { return TIM2->CNT; }
bool StmRtc::set(const UtcCalendar &date) {
    if (!rtc_ready)
        return false;
    std::uint64_t seconds{};
    if (!utc_from_calendar(date, seconds))
        return false;
    RTC_DateTypeDef day{};
    day.Year = static_cast<std::uint8_t>(date.year - 2000);
    day.Month = date.month;
    day.Date = date.day;
    day.WeekDay = static_cast<std::uint8_t>((seconds / 86400 + 3) % 7 + 1);
    RTC_TimeTypeDef time{};
    time.Hours = date.hour;
    time.Minutes = date.minute;
    time.Seconds = date.second;
    if (HAL_RTC_SetDate(&hrtc, &day, RTC_FORMAT_BIN) != HAL_OK ||
        HAL_RTC_SetTime(&hrtc, &time, RTC_FORMAT_BIN) != HAL_OK ||
        HAL_RTC_WaitForSynchro(&hrtc) != HAL_OK) {
        rtc_ready = false;
        return false;
    }
    return true;
}
bool StmRtc::read(UtcCalendar &date, std::uint16_t &ticks) {
    if (!rtc_ready)
        return false;
    RTC_TimeTypeDef time{};
    RTC_DateTypeDef day{};
    if (HAL_RTC_GetTime(&hrtc, &time, RTC_FORMAT_BIN) != HAL_OK ||
        HAL_RTC_GetDate(&hrtc, &day, RTC_FORMAT_BIN) != HAL_OK || time.SubSeconds > 249u) {
        rtc_ready = false;
        return false;
    }
    date = {static_cast<std::uint16_t>(2000u + day.Year), day.Month, day.Date,
            time.Hours, time.Minutes, time.Seconds};
    ticks = static_cast<std::uint16_t>(249u - time.SubSeconds);
    return true;
}
ImuEdge imu_edge() {
    const auto mask = __get_PRIMASK();
    __disable_irq();
    const ImuEdge e{imu_time, imu_count};
    __set_PRIMASK(mask);
    return e;
}
std::uint16_t supply_mv() {
    if (HAL_ADC_Start(&hadc1) != HAL_OK)
        return 0;
    if (HAL_ADC_PollForConversion(&hadc1, 2) != HAL_OK) {
        HAL_ADC_Stop(&hadc1);
        return 0;
    }
    const auto raw = HAL_ADC_GetValue(&hadc1);
    HAL_ADC_Stop(&hadc1);
    // Nominal VDDA=3300mV, 100k/100k divider. Calibrate VDDA for precision.
    return static_cast<std::uint16_t>((raw * 6600u + 2047u) / 4095u);
}
Status StmSpi::exchange(const std::uint8_t *tx, std::uint8_t *rx, std::size_t n) {
    if (!tx || !rx || !n || n > 65535)
        return Status::invalid;
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_1, GPIO_PIN_SET);
    HAL_GPIO_WritePin(port_, pin_, GPIO_PIN_RESET);
    const auto s =
        HAL_SPI_TransmitReceive(&hspi1, const_cast<std::uint8_t *>(tx), rx, static_cast<std::uint16_t>(n), 5);
    HAL_GPIO_WritePin(port_, pin_, GPIO_PIN_SET);
    return status(s);
}
Status StmI2c::write(const std::uint8_t *d, std::size_t n) {
    if (!d || !n || n > 65535)
        return Status::invalid;
    return status(HAL_I2C_Master_Transmit(&hi2c1, address_, const_cast<std::uint8_t *>(d), n, 5));
}
Status StmI2c::read(std::uint8_t *d, std::size_t n) {
    if (!d || !n || n > 65535)
        return Status::invalid;
    return status(HAL_I2C_Master_Receive(&hi2c1, address_, d, n, 5));
}
Status StmI2c::read_register(std::uint8_t reg, std::uint8_t *d, std::size_t n) {
    if (!d || !n || n > 65535)
        return Status::invalid;
    return status(HAL_I2C_Mem_Read(&hi2c1, address_, reg, I2C_MEMADD_SIZE_8BIT, d, n, 5));
}
Serial::ReadResult Serial::read_char(char &c) {
    const auto mask = __get_PRIMASK();
    __disable_irq();
    auto result = ReadResult::empty;
    if (rx_gap) {
        rx_gap = false;
        result = ReadResult::gap;
    } else if (rx_ring.pop(c)) {
        result = ReadResult::byte;
    }
    __set_PRIMASK(mask);
    return result;
}
std::size_t Serial::available() const { return tx_ring.size() - 1 - (tx_head - tx_tail); }
bool Serial::write(const std::uint8_t *d, std::size_t n) {
    if (n > available())
        return false;
    auto head = tx_head;
    for (std::size_t i = 0; i < n; ++i)
        tx_ring[(head + i) % tx_ring.size()] = d[i];
    __DMB();
    tx_head = head + n;
    return true;
}
void Serial::poll() {
    if (tx_inflight || tx_head == tx_tail)
        return;
    const auto start = tx_tail % tx_ring.size();
    auto n = tx_head - tx_tail;
    if (n > tx_ring.size() - start)
        n = tx_ring.size() - start;
    if (n > 512)
        n = 512;
    tx_inflight = n;
    __DMB();
    if (HAL_UART_Transmit_IT(&huart1, tx_ring.data() + start, static_cast<std::uint16_t>(n)) != HAL_OK)
        tx_inflight = 0;
}
} // namespace uw::board
extern "C" void EXTI0_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_0); }
extern "C" void HAL_GPIO_EXTI_Callback(std::uint16_t pin) {
    if (pin == GPIO_PIN_0) {
        imu_time = TIM2->CNT;
        imu_count = imu_count + 1;
    }
}
extern "C" void USART1_IRQHandler(void) { HAL_UART_IRQHandler(&huart1); }
extern "C" void HAL_UART_TxCpltCallback(UART_HandleTypeDef *uart) {
    if (uart == &huart1) {
        tx_tail = tx_tail + tx_inflight;
        __DMB();
        tx_inflight = 0;
    }
}
extern "C" void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart) {
    // HAL may complete a byte before reporting its error. Leave rearming to the error callback then.
    if (uart != &huart1 || uart->ErrorCode != HAL_UART_ERROR_NONE)
        return;
    if (!rx_ring.push(static_cast<char>(rx_byte))) {
        rx_buffer_overruns = rx_buffer_overruns + 1;
        mark_rx_gap();
    }
    HAL_UART_Receive_IT(uart, &rx_byte, 1);
}
extern "C" void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart) {
    if (uart != &huart1)
        return;
    rx_uart_errors = rx_uart_errors + 1;
    mark_rx_gap();
    // An overrun aborts RX, but some errors leave the original receive armed.
    if (uart->RxState == HAL_UART_STATE_READY)
        HAL_UART_Receive_IT(uart, &rx_byte, 1);
}
// Embedded application uses static allocation only. Delete is needed by virtual destructors.
void operator delete(void *) noexcept {}
void operator delete(void *, std::size_t) noexcept {}
extern "C" void __cxa_pure_virtual(void) { Error_Handler(); }

// Bare-metal firmware never terminates; global objects have static lifetime.
extern "C" {

int __aeabi_atexit(void *, void (*)(void *), void *) { return 0; }
}

#include "uw_board.hpp"
#include <new>
namespace {
volatile std::uint32_t acc_time{}, gyr_time{}, acc_count{}, gyr_count{};
std::array<std::uint8_t, 2048> tx_ring{};
volatile std::uint32_t tx_head{}, tx_tail{}, tx_inflight{};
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
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0 | GPIO_PIN_1, GPIO_PIN_SET);
    GPIO_InitTypeDef gpio{};
    gpio.Pin = GPIO_PIN_4;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_0 | GPIO_PIN_1;
    HAL_GPIO_Init(GPIOB, &gpio);
    gpio.Pin = GPIO_PIN_0 | GPIO_PIN_1;
    gpio.Mode = GPIO_MODE_IT_RISING;
    gpio.Pull = GPIO_PULLDOWN;
    HAL_GPIO_Init(GPIOA, &gpio);
    gpio.Pin = GPIO_PIN_8;
    gpio.Mode = GPIO_MODE_INPUT;
    HAL_GPIO_Init(GPIOA, &gpio);
}
namespace uw::board {
void initialize() {
    uw_generated_initialize();
    __HAL_RCC_TIM2_CLK_ENABLE();
    TIM2->CR1 = 0;
    TIM2->PSC = HAL_RCC_GetPCLK1Freq() / 1000000u - 1;
    TIM2->ARR = 0xffffffffu;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CNT = 0;
    TIM2->CR1 = TIM_CR1_CEN;
    HAL_NVIC_SetPriority(EXTI0_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    HAL_NVIC_SetPriority(EXTI1_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(EXTI1_IRQn);
    HAL_NVIC_SetPriority(USART1_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}
std::uint32_t StmClock::micros() const { return TIM2->CNT; }
Edges edges() {
    const auto mask = __get_PRIMASK();
    __disable_irq();
    Edges e{acc_time, gyr_time, acc_count, gyr_count};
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
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0 | GPIO_PIN_1, GPIO_PIN_SET);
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
bool Serial::read_char(char &c) {
    std::uint8_t v{};
    if (__HAL_UART_GET_FLAG(&huart1, UART_FLAG_ORE))
        __HAL_UART_CLEAR_OREFLAG(&huart1);
    if (HAL_UART_Receive(&huart1, &v, 1, 0) != HAL_OK)
        return false;
    c = static_cast<char>(v);
    return true;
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
    if (n > 64)
        n = 64;
    tx_inflight = n;
    __DMB();
    if (HAL_UART_Transmit_IT(&huart1, tx_ring.data() + start, static_cast<std::uint16_t>(n)) != HAL_OK)
        tx_inflight = 0;
}
} // namespace uw::board
extern "C" void EXTI0_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_0); }
extern "C" void EXTI1_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_1); }
extern "C" void HAL_GPIO_EXTI_Callback(std::uint16_t pin) {
    if (pin == GPIO_PIN_0) {
        acc_time = TIM2->CNT;
        acc_count = acc_count + 1;
    }
    if (pin == GPIO_PIN_1) {
        gyr_time = TIM2->CNT;
        gyr_count = gyr_count + 1;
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
extern "C" void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart) {
    if (uart == &huart1)
        tx_inflight = 0; // Retry queued bytes; RX polling clears overrun.
}
// Embedded application uses static allocation only. Delete is needed by virtual destructors.
void operator delete(void *) noexcept {}
void operator delete(void *, std::size_t) noexcept {}
extern "C" void __cxa_pure_virtual(void) { Error_Handler(); }
extern "C" void _init(void) {}
extern "C" void _fini(void) {}
// Bare-metal firmware never terminates; global objects have static lifetime.
extern "C" {
void *__dso_handle = nullptr;
int __aeabi_atexit(void *, void (*)(void *), void *) { return 0; }
}


/**
 * @file cubemx_bridge.c
 * @brief  Reuse CubeMX static initializers WITHOUT modifying generated files.
 *         The generated entry point is not linked as the actual main.
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */

#define main uw_unused_cubemx_main
#include UW_CUBEMX_MAIN
#undef main
extern void uw_board_gpio_init(void);
int uw_generated_rtc_initialize(void) {
    if (!(RCC->CSR & RCC_CSR_LSIRDY)) {
        RCC->CSR |= RCC_CSR_LSION;
        const uint32_t start = HAL_GetTick();
        while (!(RCC->CSR & RCC_CSR_LSIRDY) && HAL_GetTick() - start < 10u) {
        }
        if (!(RCC->CSR & RCC_CSR_LSIRDY))
            return 0;
    }
    RCC_PeriphCLKInitTypeDef peripheral = {0};
    peripheral.PeriphClockSelection = RCC_PERIPHCLK_RTC;
    peripheral.RTCClockSelection = RCC_RTCCLKSOURCE_LSI;
    if (HAL_RCCEx_PeriphCLKConfig(&peripheral) != HAL_OK)
        return 0;
    __HAL_RCC_RTC_ENABLE();
    hrtc.Instance = RTC;
    hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
    hrtc.Init.AsynchPrediv = 127;
    hrtc.Init.SynchPrediv = 249; /* Nominal LSI 32 kHz / 128 / 250 = 1 Hz. */
    hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
    hrtc.Init.OutPutRemap = RTC_OUTPUT_REMAP_NONE;
    hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
    hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
    hrtc.State = HAL_RTC_STATE_READY; /* Clock is set above; bypass generated fatal-error MSP. */
    if (HAL_RTC_Init(&hrtc) != HAL_OK)
        return 0;
    if ((RTC->PRER & RTC_PRER_PREDIV_S) != 249u ||
        ((RTC->PRER & RTC_PRER_PREDIV_A) >> RTC_PRER_PREDIV_A_Pos) != 127u) {
        __HAL_RTC_WRITEPROTECTION_DISABLE(&hrtc);
        RTC->ISR |= RTC_ISR_INIT;
        const uint32_t started = HAL_GetTick();
        while (!(RTC->ISR & RTC_ISR_INITF) && HAL_GetTick() - started < 100u) {
        }
        if (!(RTC->ISR & RTC_ISR_INITF)) {
            __HAL_RTC_WRITEPROTECTION_ENABLE(&hrtc);
            return 0;
        }
        RTC->PRER = (127u << RTC_PRER_PREDIV_A_Pos) | 249u;
        RTC->ISR &= ~RTC_ISR_INIT;
        __HAL_RTC_WRITEPROTECTION_ENABLE(&hrtc);
        if (HAL_RTC_WaitForSynchro(&hrtc) != HAL_OK)
            return 0;
    }
    return 1;
}
void uw_generated_initialize(uint32_t uart_baud) {
    HAL_Init();
    SystemClock_Config();
    // Do not call generated MX_GPIO_Init: it drives the IMU DRDY pin as an output.
    uw_board_gpio_init();
    MX_ADC1_Init();
    MX_I2C1_Init();
    MX_SPI1_Init();
    MX_USART1_UART_Init();
    // Override unsafe/generated defaults here, outside mcu/.
    huart1.Init.BaudRate = uart_baud;
    if (HAL_UART_Init(&huart1) != HAL_OK)
        Error_Handler();
    hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
    hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_16; /* 80 MHz / 16 = 5 MHz */
    hspi1.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    if (HAL_SPI_Init(&hspi1) != HAL_OK)
        Error_Handler();
    ADC_ChannelConfTypeDef channel = {0};
    channel.Channel = ADC_CHANNEL_8;
    channel.Rank = ADC_REGULAR_RANK_1;
    channel.SamplingTime = ADC_SAMPLETIME_247CYCLES_5;
    channel.SingleDiff = ADC_SINGLE_ENDED;
    channel.OffsetNumber = ADC_OFFSET_NONE;
    if (HAL_ADC_ConfigChannel(&hadc1, &channel) != HAL_OK)
        Error_Handler();
    if (HAL_ADCEx_Calibration_Start(&hadc1, ADC_SINGLE_ENDED) != HAL_OK)
        Error_Handler();
    // Keep generated 100-kHz I2C timing. The IMU FIFO absorbs these longer transactions.
}
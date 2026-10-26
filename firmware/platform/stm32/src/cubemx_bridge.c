/*
 * Reuse CubeMX static initializers WITHOUT modifying generated files.
 * The generated entry point is not linked as the actual main.
 */
#define main uw_unused_cubemx_main
#include UW_CUBEMX_MAIN
#undef main
extern void uw_board_gpio_init(void);
void uw_generated_initialize(void) {
    HAL_Init();
    SystemClock_Config();
    // Do not call generated MX_GPIO_Init: it drives the IMU's DRDY pins as outputs.
    uw_board_gpio_init();
    MX_ADC1_Init();
    MX_I2C1_Init();
    MX_SPI1_Init();
    MX_USART1_UART_Init();
    // Override unsafe/generated defaults here, outside mcu/.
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
    // Keep generated 100-kHz I2C timing. IMU FIFOs absorb these longer transactions.
}
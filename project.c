#include "def.h"
#include "stm32f7xx_hal.h"
#include <stdint.h>

/* All LED and segment outputs are active low. */
typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;
} Pin;

static const Pin board_leds[] = {
    {GPIOG, GPIO_PIN_12}, {GPIOE, GPIO_PIN_5},
    {GPIOE, GPIO_PIN_4}, {GPIOG, GPIO_PIN_10}
};
/* The external logic receives a three-bit phase number. */
static const Pin phase_pins[] = {
    {GPIOG, GPIO_PIN_6}, {GPIOC, GPIO_PIN_6}, {GPIOC, GPIO_PIN_7}
};
static const Pin segments[] = {
    {GPIOB, GPIO_PIN_8}, {GPIOB, GPIO_PIN_7}, {GPIOC, GPIO_PIN_1},
    {GPIOC, GPIO_PIN_2}, {GPIOG, GPIO_PIN_7}, {GPIOB, GPIO_PIN_9},
    {GPIOA, GPIO_PIN_3}
};
static const Pin pedestrian[] = {
    {GPIOA, GPIO_PIN_2}, {GPIOA, GPIO_PIN_8}
};
static const uint8_t digit_segments[] = {
    0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07
};

enum { PHASE_COUNT = 8, SHORT_PHASE = 2, LONG_PHASE = 7 };

static void system_clock_config(void)
{
    RCC_OscInitTypeDef oscillator = {0};
    RCC_ClkInitTypeDef clock = {0};

    oscillator.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    oscillator.HSEState = RCC_HSE_ON;
    oscillator.HSIState = RCC_HSI_OFF;
    oscillator.PLL.PLLState = RCC_PLL_ON;
    oscillator.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    oscillator.PLL.PLLM = 25;
    oscillator.PLL.PLLN = 432;
    oscillator.PLL.PLLP = RCC_PLLP_DIV2;
    oscillator.PLL.PLLQ = 9;
    if (HAL_RCC_OscConfig(&oscillator) != HAL_OK ||
        HAL_PWREx_EnableOverDrive() != HAL_OK) {
        while (1) { }
    }

    clock.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                      RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clock.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clock.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clock.APB1CLKDivider = RCC_HCLK_DIV4;
    clock.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&clock, FLASH_LATENCY_7) != HAL_OK) {
        while (1) { }
    }
}

static void write_pin(Pin pin, int high)
{
    /* BSRR is write-only: never use read-modify-write on it. */
    pin.port->BSRR = high ? pin.pin : (uint32_t)pin.pin << 16;
}

static void configure_output(Pin pin)
{
    GPIO_InitTypeDef config = {0};
    config.Pin = pin.pin;
    config.Mode = GPIO_MODE_OUTPUT_PP;
    config.Pull = GPIO_PULLUP;
    config.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(pin.port, &config);
}

static void configure_input(GPIO_TypeDef *port, uint16_t pin)
{
    GPIO_InitTypeDef config = {0};
    config.Pin = pin;
    config.Mode = GPIO_MODE_INPUT;
    config.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(port, &config);
}

static void init_gpio(void)
{
    unsigned int i;
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    for (i = 0; i < 4; ++i) {
        write_pin(board_leds[i], 1);
        configure_output(board_leds[i]);
    }
    for (i = 0; i < 3; ++i) {
        write_pin(phase_pins[i], 0);
        configure_output(phase_pins[i]);
    }
    for (i = 0; i < 7; ++i) {
        write_pin(segments[i], 1);
        configure_output(segments[i]);
    }
    for (i = 0; i < 2; ++i) {
        write_pin(pedestrian[i], 0);
        configure_output(pedestrian[i]);
    }
    configure_input(GPIOB, GPIO_PIN_4);  /* external skip switch */
    configure_input(GPIOG, GPIO_PIN_3);  /* board SW1 */
    configure_input(GPIOC, GPIO_PIN_12); /* second board button */
}

static void show_count(unsigned int count)
{
    unsigned int i;
    for (i = 0; i < 4; ++i)
        write_pin(board_leds[i], (count & (1U << i)) == 0);
}

static void show_phase(unsigned int phase)
{
    unsigned int i;
    unsigned int code = phase - 1;
    for (i = 0; i < 3; ++i)
        write_pin(phase_pins[i], (code & (1U << i)) != 0);
}

static void show_digit(int digit)
{
    unsigned int i;
    uint8_t pattern = (digit >= 0 && digit < 8) ? digit_segments[digit] : 0;
    for (i = 0; i < 7; ++i)
        write_pin(segments[i], (pattern & (1U << i)) == 0);
}

static int pin_is_high(GPIO_TypeDef *port, uint16_t pin)
{
    return HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_SET;
}

/* Keep the original loop-based timing until it can be calibrated on hardware. */
static void run_phase(unsigned int phase, unsigned int *count)
{
    int32_t remaining = (int32_t)((phase % 2 ? LONG_PHASE : SHORT_PHASE) *
                                  (phase == 1 ? 1000000 : 1200000));
    int timer = 7;
    int skip_pressed = 0;
    int reset_pressed = 0;
    int pedestrian_on = 1;

    write_pin(pedestrian[0], 0);
    write_pin(pedestrian[1], 0);
    show_phase(phase);
    show_digit(phase == 1 ? timer : -1);

    while (remaining-- > 0) {
        int skip = pin_is_high(GPIOB, GPIO_PIN_4);
        int reset = pin_is_high(GPIOG, GPIO_PIN_3);
        int other = pin_is_high(GPIOC, GPIO_PIN_12);

        if (phase == 1 && remaining % 1000000 == 0) {
            --timer;
            show_digit(timer);
        }
        if (((phase == 5 && remaining < 2400000) ||
             (phase == 1 && remaining < 2000000)) &&
            remaining % 200000 == 0) {
            pedestrian_on = !pedestrian_on;
            write_pin(pedestrian[phase == 1 ? 1 : 0], !pedestrian_on);
        }
        if (skip_pressed && !skip)
            break;
        skip_pressed = skip;
        if (reset_pressed && !reset && !other) {
            *count = 0;
            show_count(*count);
        }
        reset_pressed = reset && !other;
    }
}

int main(void)
{
    unsigned int phase = 1;
    unsigned int count = 0;

    SCB_EnableICache();
    SCB_EnableDCache();
    HAL_Init();
    system_clock_config();
    init_gpio();

    for (;;) {
        show_count(count);
        run_phase(phase, &count);
        if (++phase > PHASE_COUNT) {
            phase = 1;
            ++count;
        }
    }
}

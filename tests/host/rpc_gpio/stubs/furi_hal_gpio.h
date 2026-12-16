#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t port_id;
} GPIO_TypeDef;

typedef struct {
    GPIO_TypeDef* port;
    uint16_t pin;
} GpioPin;

typedef enum {
    GpioModeInput,
    GpioModeOutputPushPull,
    GpioModeOutputOpenDrain,
    GpioModeAltFunctionPushPull,
    GpioModeAltFunctionOpenDrain,
    GpioModeAnalog,
} GpioMode;

typedef enum {
    GpioPullNo,
    GpioPullUp,
    GpioPullDown,
} GpioPull;

typedef enum {
    GpioSpeedLow,
    GpioSpeedMedium,
    GpioSpeedHigh,
    GpioSpeedVeryHigh,
} GpioSpeed;

#define LL_GPIO_MODE_INPUT     (0U)
#define LL_GPIO_MODE_OUTPUT    (1U)
#define LL_GPIO_MODE_ALTERNATE (2U)
#define LL_GPIO_MODE_ANALOG    (3U)

uint32_t LL_GPIO_GetPinMode(const GPIO_TypeDef* port, uint32_t pin);

void furi_hal_gpio_init(const GpioPin* gpio, GpioMode mode, GpioPull pull, GpioSpeed speed);
void furi_hal_gpio_init_simple(const GpioPin* gpio, GpioMode mode);
void furi_hal_gpio_write(const GpioPin* gpio, bool state);
bool furi_hal_gpio_read(const GpioPin* gpio);

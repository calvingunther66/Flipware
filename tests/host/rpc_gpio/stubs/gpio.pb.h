#pragma once
#include <stdint.h>

typedef enum _PB_Gpio_GpioPin {
    PB_Gpio_GpioPin_PC0 = 0,
    PB_Gpio_GpioPin_PC1 = 1,
    PB_Gpio_GpioPin_PC3 = 2,
    PB_Gpio_GpioPin_PB2 = 3,
    PB_Gpio_GpioPin_PB3 = 4,
    PB_Gpio_GpioPin_PA4 = 5,
    PB_Gpio_GpioPin_PA6 = 6,
    PB_Gpio_GpioPin_PA7 = 7,
} PB_Gpio_GpioPin;

typedef enum _PB_Gpio_GpioPinMode {
    PB_Gpio_GpioPinMode_OUTPUT = 0,
    PB_Gpio_GpioPinMode_INPUT = 1,
} PB_Gpio_GpioPinMode;

typedef enum _PB_Gpio_GpioInputPull {
    PB_Gpio_GpioInputPull_NO = 0,
    PB_Gpio_GpioInputPull_UP = 1,
    PB_Gpio_GpioInputPull_DOWN = 2,
} PB_Gpio_GpioInputPull;

typedef enum _PB_Gpio_GpioOtgMode {
    PB_Gpio_GpioOtgMode_OFF = 0,
    PB_Gpio_GpioOtgMode_ON = 1,
} PB_Gpio_GpioOtgMode;

typedef struct _PB_Gpio_SetPinMode {
    PB_Gpio_GpioPin pin;
    PB_Gpio_GpioPinMode mode;
} PB_Gpio_SetPinMode;

typedef struct _PB_Gpio_SetInputPull {
    PB_Gpio_GpioPin pin;
    PB_Gpio_GpioInputPull pull_mode;
} PB_Gpio_SetInputPull;

typedef struct _PB_Gpio_GetPinMode {
    PB_Gpio_GpioPin pin;
} PB_Gpio_GetPinMode;

typedef struct _PB_Gpio_GetPinModeResponse {
    PB_Gpio_GpioPinMode mode;
} PB_Gpio_GetPinModeResponse;

typedef struct _PB_Gpio_ReadPin {
    PB_Gpio_GpioPin pin;
} PB_Gpio_ReadPin;

typedef struct _PB_Gpio_ReadPinResponse {
    uint32_t value;
} PB_Gpio_ReadPinResponse;

typedef struct _PB_Gpio_WritePin {
    PB_Gpio_GpioPin pin;
    uint32_t value;
} PB_Gpio_WritePin;

typedef struct _PB_Gpio_GetOtgMode {
    char dummy_field;
} PB_Gpio_GetOtgMode;

typedef struct _PB_Gpio_GetOtgModeResponse {
    PB_Gpio_GpioOtgMode mode;
} PB_Gpio_GetOtgModeResponse;

typedef struct _PB_Gpio_SetOtgMode {
    PB_Gpio_GpioOtgMode mode;
} PB_Gpio_SetOtgMode;

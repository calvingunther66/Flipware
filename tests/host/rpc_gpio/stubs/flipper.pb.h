#pragma once
#include <pb.h>
#include <gpio.pb.h>

typedef enum _PB_CommandStatus {
    PB_CommandStatus_OK = 0,
    PB_CommandStatus_ERROR = 1,
    PB_CommandStatus_ERROR_DECODE = 2,
    PB_CommandStatus_ERROR_NOT_IMPLEMENTED = 3,
    PB_CommandStatus_ERROR_BUSY = 4,
    PB_CommandStatus_ERROR_CONTINUOUS_COMMAND_INTERRUPTED = 14,
    PB_CommandStatus_ERROR_INVALID_PARAMETERS = 15,
    PB_CommandStatus_ERROR_GPIO_MODE_INCORRECT = 58,
    PB_CommandStatus_ERROR_GPIO_UNKNOWN_PIN_MODE = 59,
} PB_CommandStatus;

enum {
    PB_Main_empty_tag = 4,
    PB_Main_gpio_set_pin_mode_tag = 49,
    PB_Main_gpio_set_input_pull_tag = 50,
    PB_Main_gpio_get_pin_mode_tag = 51,
    PB_Main_gpio_get_pin_mode_response_tag = 52,
    PB_Main_gpio_read_pin_tag = 53,
    PB_Main_gpio_read_pin_response_tag = 54,
    PB_Main_gpio_write_pin_tag = 55,
    PB_Main_gpio_get_otg_mode_tag = 69,
    PB_Main_gpio_get_otg_mode_response_tag = 70,
    PB_Main_gpio_set_otg_mode_tag = 71,
};

typedef struct _PB_Main {
    uint32_t command_id;
    PB_CommandStatus command_status;
    bool has_next;
    pb_size_t which_content;
    union {
        PB_Gpio_SetPinMode gpio_set_pin_mode;
        PB_Gpio_SetInputPull gpio_set_input_pull;
        PB_Gpio_GetPinMode gpio_get_pin_mode;
        PB_Gpio_GetPinModeResponse gpio_get_pin_mode_response;
        PB_Gpio_ReadPin gpio_read_pin;
        PB_Gpio_ReadPinResponse gpio_read_pin_response;
        PB_Gpio_WritePin gpio_write_pin;
        PB_Gpio_GetOtgMode gpio_get_otg_mode;
        PB_Gpio_GetOtgModeResponse gpio_get_otg_mode_response;
        PB_Gpio_SetOtgMode gpio_set_otg_mode;
    } content;
} PB_Main;

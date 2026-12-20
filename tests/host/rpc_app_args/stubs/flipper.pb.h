#pragma once
#include <pb.h>

typedef enum {
    PB_CommandStatus_OK = 0,
    PB_CommandStatus_ERROR = 1,
    PB_CommandStatus_ERROR_DECODE = 2,
    PB_CommandStatus_ERROR_NOT_IMPLEMENTED = 3,
    PB_CommandStatus_ERROR_BUSY = 4,
    PB_CommandStatus_ERROR_APP_CANT_START = 11,
    PB_CommandStatus_ERROR_APP_SYSTEM_LOCKED = 12,
    PB_CommandStatus_ERROR_APP_NOT_RUNNING = 13,
    PB_CommandStatus_ERROR_APP_CMD_ERROR = 14,
    PB_CommandStatus_ERROR_INVALID_PARAMETERS = 15,
} PB_CommandStatus;

typedef enum {
    PB_App_AppState_APP_CLOSED = 0,
    PB_App_AppState_APP_STARTED = 1,
} PB_App_AppState;

typedef struct {
    char* name;
    char* args;
} PB_App_StartRequest;

typedef struct {
    bool locked;
} PB_App_LockStatusResponse;

typedef struct {
    char* path;
} PB_App_AppLoadFileRequest;

typedef struct {
    char* args;
    int32_t index;
} PB_App_AppButtonPressRequest;

typedef struct {
    char* args;
    int32_t index;
} PB_App_AppButtonPressReleaseRequest;

typedef struct {
    PB_App_AppState state;
} PB_App_AppStateResponse;

typedef struct {
    uint32_t code;
    char* text;
} PB_App_GetErrorResponse;

typedef struct {
    pb_bytes_array_t* data;
} PB_App_DataExchangeRequest;

enum {
    PB_Main_empty_tag = 4,
    PB_Main_app_start_request_tag = 16,
    PB_Main_app_lock_status_request_tag = 17,
    PB_Main_app_lock_status_response_tag = 18,
    PB_Main_app_exit_request_tag = 47,
    PB_Main_app_load_file_request_tag = 48,
    PB_Main_app_button_press_request_tag = 49,
    PB_Main_app_button_release_request_tag = 50,
    PB_Main_app_state_response_tag = 51,
    PB_Main_app_get_error_request_tag = 63,
    PB_Main_app_get_error_response_tag = 64,
    PB_Main_app_data_exchange_request_tag = 65,
    PB_Main_app_button_press_release_request_tag = 71,
};

typedef struct {
    uint32_t command_id;
    PB_CommandStatus command_status;
    bool has_next;
    pb_size_t which_content;
    union {
        PB_App_StartRequest app_start_request;
        PB_App_LockStatusResponse app_lock_status_response;
        PB_App_AppLoadFileRequest app_load_file_request;
        PB_App_AppButtonPressRequest app_button_press_request;
        PB_App_AppButtonPressReleaseRequest app_button_press_release_request;
        PB_App_AppStateResponse app_state_response;
        PB_App_GetErrorResponse app_get_error_response;
        PB_App_DataExchangeRequest app_data_exchange_request;
    } content;
} PB_Main;

#define PB_Main_init_default \
    {                        \
        0,                   \
        PB_CommandStatus_OK, \
        false,               \
        0,                   \
        {{NULL, NULL}},      \
    }

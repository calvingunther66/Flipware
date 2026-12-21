#pragma once
#include <pb.h>

typedef enum {
    PB_CommandStatus_OK = 0,
    PB_CommandStatus_ERROR = 1,
    PB_CommandStatus_ERROR_DECODE = 2,
    PB_CommandStatus_ERROR_NOT_IMPLEMENTED = 3,
    PB_CommandStatus_ERROR_BUSY = 4,
    PB_CommandStatus_ERROR_CONTINUOUS_COMMAND_INTERRUPTED = 14,
    PB_CommandStatus_ERROR_INVALID_PARAMETERS = 15,
} PB_CommandStatus;

typedef enum {
    PB_System_RebootRequest_RebootMode_OS = 0,
    PB_System_RebootRequest_RebootMode_DFU = 1,
    PB_System_RebootRequest_RebootMode_UPDATE = 2,
} PB_System_RebootRequest_RebootMode;

typedef enum {
    PB_System_UpdateResponse_UpdateResultCode_OK = 0,
    PB_System_UpdateResponse_UpdateResultCode_ManifestPathInvalid = 1,
    PB_System_UpdateResponse_UpdateResultCode_ManifestFolderNotFound = 2,
    PB_System_UpdateResponse_UpdateResultCode_ManifestInvalid = 3,
    PB_System_UpdateResponse_UpdateResultCode_StageMissing = 4,
    PB_System_UpdateResponse_UpdateResultCode_StageIntegrityError = 5,
    PB_System_UpdateResponse_UpdateResultCode_ManifestPointerError = 6,
    PB_System_UpdateResponse_UpdateResultCode_TargetMismatch = 7,
    PB_System_UpdateResponse_UpdateResultCode_OutdatedManifestVersion = 8,
    PB_System_UpdateResponse_UpdateResultCode_IntFull = 9,
    PB_System_UpdateResponse_UpdateResultCode_UnspecifiedError = 10,
} PB_System_UpdateResponse_UpdateResultCode;

typedef struct {
    pb_bytes_array_t* data;
} PB_System_PingRequest;

typedef struct {
    pb_bytes_array_t* data;
} PB_System_PingResponse;

typedef struct {
    PB_System_RebootRequest_RebootMode mode;
} PB_System_RebootRequest;

typedef struct {
    char* key;
    char* value;
} PB_System_DeviceInfoResponse;

typedef struct {
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t day;
    uint8_t month;
    uint16_t year;
    uint8_t weekday;
} PB_System_DateTime;

typedef struct {
    bool has_datetime;
    PB_System_DateTime datetime;
} PB_System_GetDateTimeResponse;

typedef struct {
    bool has_datetime;
    PB_System_DateTime datetime;
} PB_System_SetDateTimeRequest;

typedef struct {
    uint32_t major;
    uint32_t minor;
} PB_System_ProtobufVersionResponse;

typedef struct {
    char* update_manifest;
} PB_System_UpdateRequest;

typedef struct {
    PB_System_UpdateResponse_UpdateResultCode code;
} PB_System_UpdateResponse;

typedef struct {
    char* key;
} PB_Property_GetRequest;

typedef struct {
    char* key;
    char* value;
} PB_Property_GetResponse;

enum {
    PB_Main_empty_tag = 4,
    PB_Main_system_ping_request_tag = 5,
    PB_Main_system_ping_response_tag = 6,
    PB_Main_system_reboot_request_tag = 31,
    PB_Main_system_device_info_request_tag = 32,
    PB_Main_system_device_info_response_tag = 33,
    PB_Main_system_factory_reset_request_tag = 34,
    PB_Main_system_get_datetime_request_tag = 35,
    PB_Main_system_get_datetime_response_tag = 36,
    PB_Main_system_set_datetime_request_tag = 37,
    PB_Main_system_play_audiovisual_alert_request_tag = 38,
    PB_Main_system_protobuf_version_request_tag = 39,
    PB_Main_system_protobuf_version_response_tag = 40,
    PB_Main_system_update_request_tag = 41,
    PB_Main_system_update_response_tag = 42,
    PB_Main_system_power_info_request_tag = 44,
    PB_Main_system_power_info_response_tag = 45,
    PB_Main_property_get_request_tag = 61,
    PB_Main_property_get_response_tag = 62,
};

typedef struct {
    uint32_t command_id;
    PB_CommandStatus command_status;
    bool has_next;
    pb_size_t which_content;
    union {
        PB_System_PingRequest system_ping_request;
        PB_System_PingResponse system_ping_response;
        PB_System_RebootRequest system_reboot_request;
        PB_System_DeviceInfoResponse system_device_info_response;
        PB_System_GetDateTimeResponse system_get_datetime_response;
        PB_System_SetDateTimeRequest system_set_datetime_request;
        PB_System_ProtobufVersionResponse system_protobuf_version_response;
        PB_System_UpdateRequest system_update_request;
        PB_System_UpdateResponse system_update_response;
        PB_Property_GetRequest property_get_request;
        PB_Property_GetResponse property_get_response;
    } content;
} PB_Main;

#define PB_Main_init_default \
    {                        \
        0,                   \
        PB_CommandStatus_OK, \
        false,               \
        0,                   \
        {{NULL}},            \
    }

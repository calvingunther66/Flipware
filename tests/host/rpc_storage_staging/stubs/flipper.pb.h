#pragma once
#include <storage.pb.h>

typedef enum {
    PB_CommandStatus_OK = 0,
    PB_CommandStatus_ERROR = 1,
    PB_CommandStatus_ERROR_DECODE = 2,
    PB_CommandStatus_ERROR_NOT_IMPLEMENTED = 3,
    PB_CommandStatus_ERROR_BUSY = 4,
    PB_CommandStatus_ERROR_CONTINUOUS_COMMAND_INTERRUPTED = 14,
    PB_CommandStatus_ERROR_INVALID_PARAMETERS = 15,
    PB_CommandStatus_ERROR_STORAGE_NOT_READY = 5,
    PB_CommandStatus_ERROR_STORAGE_EXIST = 6,
    PB_CommandStatus_ERROR_STORAGE_NOT_EXIST = 7,
    PB_CommandStatus_ERROR_STORAGE_INVALID_PARAMETER = 8,
    PB_CommandStatus_ERROR_STORAGE_DENIED = 9,
    PB_CommandStatus_ERROR_STORAGE_INVALID_NAME = 10,
    PB_CommandStatus_ERROR_STORAGE_INTERNAL = 11,
    PB_CommandStatus_ERROR_STORAGE_NOT_IMPLEMENTED = 12,
    PB_CommandStatus_ERROR_STORAGE_ALREADY_OPEN = 13,
    PB_CommandStatus_ERROR_STORAGE_DIR_NOT_EMPTY = 18,
} PB_CommandStatus;

enum {
    PB_Main_empty_tag = 4,
    PB_Main_storage_info_request_tag = 28,
    PB_Main_storage_info_response_tag = 29,
    PB_Main_storage_timestamp_request_tag = 59,
    PB_Main_storage_timestamp_response_tag = 60,
    PB_Main_storage_stat_request_tag = 24,
    PB_Main_storage_stat_response_tag = 25,
    PB_Main_storage_list_request_tag = 7,
    PB_Main_storage_list_response_tag = 8,
    PB_Main_storage_read_request_tag = 9,
    PB_Main_storage_read_response_tag = 10,
    PB_Main_storage_write_request_tag = 11,
    PB_Main_storage_delete_request_tag = 12,
    PB_Main_storage_mkdir_request_tag = 13,
    PB_Main_storage_md5sum_request_tag = 14,
    PB_Main_storage_md5sum_response_tag = 15,
    PB_Main_storage_rename_request_tag = 30,
    PB_Main_storage_backup_create_request_tag = 41,
    PB_Main_storage_backup_restore_request_tag = 42,
    PB_Main_storage_tar_extract_request_tag = 64,
};

typedef struct {
    uint32_t command_id;
    PB_CommandStatus command_status;
    bool has_next;
    pb_size_t which_content;
    union {
        PB_Storage_InfoRequest storage_info_request;
        PB_Storage_InfoResponse storage_info_response;
        PB_Storage_TimestampRequest storage_timestamp_request;
        PB_Storage_TimestampResponse storage_timestamp_response;
        PB_Storage_StatRequest storage_stat_request;
        PB_Storage_StatResponse storage_stat_response;
        PB_Storage_ListRequest storage_list_request;
        PB_Storage_ListResponse storage_list_response;
        PB_Storage_ReadRequest storage_read_request;
        PB_Storage_ReadResponse storage_read_response;
        PB_Storage_WriteRequest storage_write_request;
        PB_Storage_DeleteRequest storage_delete_request;
        PB_Storage_MkdirRequest storage_mkdir_request;
        PB_Storage_Md5sumRequest storage_md5sum_request;
        PB_Storage_Md5sumResponse storage_md5sum_response;
        PB_Storage_RenameRequest storage_rename_request;
        PB_Storage_BackupCreateRequest storage_backup_create_request;
        PB_Storage_BackupRestoreRequest storage_backup_restore_request;
        PB_Storage_TarExtractRequest storage_tar_extract_request;
    } content;
} PB_Main;

extern const pb_msgdesc_t PB_Main_msg;

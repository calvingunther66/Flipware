#pragma once
#include <pb_decode.h>

typedef enum {
    PB_Storage_File_FileType_FILE = 0,
    PB_Storage_File_FileType_DIR = 1,
} PB_Storage_File_FileType;

typedef struct {
    PB_Storage_File_FileType type;
    char* name;
    uint32_t size;
    pb_bytes_array_t* data;
    char md5sum[33];
} PB_Storage_File;

typedef struct {
    char* path;
} PB_Storage_InfoRequest;

typedef struct {
    uint64_t total_space;
    uint64_t free_space;
} PB_Storage_InfoResponse;

typedef struct {
    char* path;
} PB_Storage_TimestampRequest;

typedef struct {
    uint32_t timestamp;
} PB_Storage_TimestampResponse;

typedef struct {
    char* path;
} PB_Storage_StatRequest;

typedef struct {
    bool has_file;
    PB_Storage_File file;
} PB_Storage_StatResponse;

typedef struct {
    char* path;
    bool include_md5;
    uint32_t filter_max_size;
} PB_Storage_ListRequest;

typedef struct {
    pb_size_t file_count;
    PB_Storage_File file[8];
} PB_Storage_ListResponse;

typedef struct {
    char* path;
} PB_Storage_ReadRequest;

typedef struct {
    bool has_file;
    PB_Storage_File file;
} PB_Storage_ReadResponse;

typedef struct {
    char* path;
    bool has_file;
    PB_Storage_File file;
} PB_Storage_WriteRequest;

typedef struct {
    char* path;
    bool recursive;
} PB_Storage_DeleteRequest;

typedef struct {
    char* path;
} PB_Storage_MkdirRequest;

typedef struct {
    char* path;
} PB_Storage_Md5sumRequest;

typedef struct {
    char md5sum[33];
} PB_Storage_Md5sumResponse;

typedef struct {
    char* old_path;
    char* new_path;
} PB_Storage_RenameRequest;

typedef struct {
    char* archive_path;
} PB_Storage_BackupCreateRequest;

typedef struct {
    char* archive_path;
} PB_Storage_BackupRestoreRequest;

typedef struct {
    char* tar_path;
    char* out_path;
} PB_Storage_TarExtractRequest;

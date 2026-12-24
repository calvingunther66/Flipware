#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RECORD_STORAGE "storage"
#define EXT_PATH(path) "/ext/" path

typedef struct Storage Storage;

typedef enum {
    FSE_OK,
    FSE_NOT_EXIST,
    FSE_EXIST,
    FSE_INTERNAL,
} FS_Error;

typedef struct {
    uint64_t size;
} FileInfo;

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);
bool storage_common_equivalent_path(Storage* storage, const char* path1, const char* path2);

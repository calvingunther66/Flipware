#pragma once
#include <storage/storage.h>
#include <core/string.h>

typedef struct StorageData StorageData;

static inline FS_Error
    storage_get_data(Storage* storage, FuriString* path, StorageData** storage_data) {
    (void)storage;
    (void)path;
    *storage_data = NULL;
    return FSE_INTERNAL;
}

static inline bool storage_path_already_open(FuriString* path, StorageData* storage_data) {
    (void)path;
    (void)storage_data;
    return false;
}

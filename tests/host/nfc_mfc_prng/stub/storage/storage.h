#pragma once
#include <stdbool.h>

#define RECORD_STORAGE "storage"
#define EXT_PATH(x)    "/ext/" x

typedef enum {
    FSE_OK,
    FSE_NOT_READY,
} FS_Error;

typedef struct Storage Storage;

void* furi_record_open(const char* name);
void furi_record_close(const char* name);
FS_Error storage_sd_status(Storage* storage);
bool storage_simply_mkdir(Storage* storage, const char* path);

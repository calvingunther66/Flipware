#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RECORD_STORAGE "storage"
#define INT_PATH(p)    "/int/" p

typedef enum {
    FSAM_READ = 1,
    FSAM_WRITE = 2,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_CREATE_ALWAYS = 2,
} FS_OpenMode;

typedef enum {
    FSE_OK = 0,
    FSE_INTERNAL = 1,
} FS_Error;

typedef struct Storage Storage;
typedef struct File File;

FS_Error storage_sd_status(Storage* storage);
bool storage_file_exists(Storage* storage, const char* path);
File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(File* file, const char* path, FS_AccessMode access, FS_OpenMode open);
bool storage_file_close(File* file);
uint64_t storage_file_size(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);
bool storage_file_sync(File* file);
bool storage_common_remove(Storage* storage, const char* path);
FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path);

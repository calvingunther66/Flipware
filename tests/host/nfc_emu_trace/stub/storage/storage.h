#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EXT_PATH(x) "/ext/" x

typedef struct Storage Storage;
typedef struct File File;

typedef enum {
    FSAM_WRITE = 1,
} FS_AccessMode;

typedef enum {
    FSOM_CREATE_ALWAYS = 1,
} FS_OpenMode;

bool storage_simply_mkdir(Storage* storage, const char* path);
File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);
bool storage_file_close(File* file);

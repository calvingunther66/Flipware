#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define RECORD_STORAGE          "storage"
#define STORAGE_EXT_PATH_PREFIX "/ext"
#define EXT_PATH(path)          STORAGE_EXT_PATH_PREFIX "/" path

typedef struct Storage Storage;
typedef struct File File;

typedef enum {
    FSAM_READ = 1 << 0,
    FSAM_WRITE = 1 << 1,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_OPEN_ALWAYS = 2,
    FSOM_CREATE_ALWAYS = 3,
} FS_OpenMode;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
size_t storage_file_read(File* file, void* buff, size_t to_read);
bool storage_file_seek(File* file, uint32_t offset, bool from_start);
bool storage_file_eof(File* file);

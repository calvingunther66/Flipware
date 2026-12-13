#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STORAGE_INT_PATH_PREFIX "/int"
#define STORAGE_EXT_PATH_PREFIX "/ext"
#define INT_PATH(path)          STORAGE_INT_PATH_PREFIX "/" path
#define EXT_PATH(path)          STORAGE_EXT_PATH_PREFIX "/" path

typedef enum {
    FSE_OK = 0,
    FSE_NOT_READY,
    FSE_EXIST,
    FSE_NOT_EXIST,
    FSE_INVALID_PARAMETER,
    FSE_DENIED,
    FSE_INVALID_NAME,
    FSE_INTERNAL,
    FSE_NOT_IMPLEMENTED,
    FSE_ALREADY_OPEN,
} FS_Error;

typedef enum {
    FSAM_READ = (1 << 0),
    FSAM_WRITE = (1 << 1),
    FSAM_READ_WRITE = FSAM_READ | FSAM_WRITE,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_OPEN_ALWAYS = 2,
    FSOM_OPEN_APPEND = 4,
    FSOM_CREATE_NEW = 8,
    FSOM_CREATE_ALWAYS = 16,
} FS_OpenMode;

typedef struct Storage Storage;
typedef struct File File;

typedef struct {
    uint8_t flags;
    uint64_t size;
} FileInfo;

#define FSF_DIRECTORY (1 << 0)

static inline bool file_info_is_dir(const FileInfo* info) {
    return info && ((info->flags & FSF_DIRECTORY) != 0U);
}

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
uint64_t storage_file_size(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);
bool storage_file_exists(Storage* storage, const char* path);
bool storage_dir_exists(Storage* storage, const char* path);
bool storage_simply_mkdir(Storage* storage, const char* path);
bool storage_dir_open(File* file, const char* path);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_maxlen);
bool storage_dir_close(File* file);
FS_Error storage_common_remove(Storage* storage, const char* path);
FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path);
FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path);

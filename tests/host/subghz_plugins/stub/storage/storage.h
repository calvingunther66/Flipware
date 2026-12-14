#pragma once
#include <furi.h>

typedef struct Storage Storage;
typedef struct File File;

typedef enum {
    FSE_OK = 0,
    FSE_NOT_EXIST = 1,
} FS_Error;

typedef enum {
    FSAM_READ = 1,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
} FS_OpenMode;

typedef struct {
    uint64_t size;
} FileInfo;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(File* file, const char* path, FS_AccessMode access_mode, FS_OpenMode open_mode);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
bool storage_file_exists(Storage* storage, const char* path);
FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);
bool storage_dir_open(File* file, const char* path);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_maxlen);
bool storage_dir_close(File* file);

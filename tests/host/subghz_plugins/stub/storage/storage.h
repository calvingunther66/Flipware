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
    FSAM_WRITE = 2,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_CREATE_ALWAYS = 2,
} FS_OpenMode;

typedef struct {
    uint64_t size;
} FileInfo;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);
bool storage_file_exists(Storage* storage, const char* path);
bool storage_simply_mkdir(Storage* storage, const char* path);
bool storage_simply_remove(Storage* storage, const char* path);
FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);
bool storage_dir_open(File* file, const char* path);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_maxlen);
bool storage_dir_close(File* file);

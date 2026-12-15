#pragma once
#include <storage/filesystem_api_defines.h>
#include <furi.h>

#define RECORD_STORAGE          "storage"
#define STORAGE_INT_PATH_PREFIX "/int"
#define EXT_PATH(path)          "/ext/" path

typedef struct Storage Storage;
typedef struct File File;

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);

bool storage_dir_open(File* file, const char* path);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length);

FS_Error storage_common_fs_info(
    Storage* storage,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space);
FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);
bool storage_simply_remove(Storage* storage, const char* path);

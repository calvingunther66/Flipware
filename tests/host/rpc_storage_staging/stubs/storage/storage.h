#pragma once
#include <furi.h>
#include <storage/filesystem_api_defines.h>

#define RECORD_STORAGE "storage"

typedef struct Storage Storage;
typedef struct File File;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
FS_Error storage_file_get_error(File* file);
uint64_t storage_file_size(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);

bool storage_dir_open(File* file, const char* path);
bool storage_dir_close(File* file);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length);

FS_Error storage_common_fs_info(
    Storage* storage,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space);
FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp);
FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);
FS_Error storage_common_remove(Storage* storage, const char* path);
FS_Error storage_common_mkdir(Storage* storage, const char* path);
FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path);
bool storage_simply_remove_recursive(Storage* storage, const char* path);

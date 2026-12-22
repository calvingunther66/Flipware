#pragma once
#include <furi.h>
#include <storage/filesystem_api_defines.h>

#define RECORD_STORAGE "storage"

typedef struct Storage Storage;
typedef struct File File;

void furi_delay_ms(uint32_t milliseconds);

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
bool storage_file_is_open(File* file);
bool storage_file_exists(Storage* storage, const char* path);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);
bool storage_file_seek(File* file, uint32_t offset, bool from_start);
uint64_t storage_file_tell(File* file);
uint64_t storage_file_size(File* file);
bool storage_dir_open(File* file, const char* path);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length);
bool storage_simply_mkdir(Storage* storage, const char* path);

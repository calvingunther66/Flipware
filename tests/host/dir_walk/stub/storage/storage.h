#pragma once

#include <furi.h>
#include <applications/services/storage/filesystem_api_defines.h>

typedef struct Storage Storage;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_is_open(File* file);
FS_Error storage_file_get_error(File* file);

bool storage_dir_open(File* file, const char* path);
bool storage_dir_close(File* file);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length);

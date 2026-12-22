#pragma once
#include_next <storage/storage.h>

bool storage_simply_remove_recursive(Storage* storage, const char* path);
FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path);
FS_Error storage_common_rename_safe(Storage* storage, const char* old_path, const char* new_path);
const char* filesystem_api_error_get_desc(FS_Error error);

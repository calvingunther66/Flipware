#pragma once
#include <storage/storage.h>

bool md5_string_calc_file(File* file, const char* path, FuriString* output, FS_Error* file_error);

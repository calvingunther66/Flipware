#pragma once

#include <core/check.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct File File;

bool storage_file_is_open(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
bool storage_file_seek(File* file, uint32_t offset, bool from_start);
uint64_t storage_file_tell(File* file);
uint64_t storage_file_size(File* file);

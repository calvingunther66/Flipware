#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RECORD_STORAGE     "storage"
#define EXT_PATH(path)     "/ext/" path
#define FSAM_READ          (1 << 0)
#define FSOM_OPEN_EXISTING (1 << 0)

typedef struct Storage Storage;
typedef struct File File;

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(File* file, const char* path, uint8_t access_mode, uint8_t open_mode);
bool storage_file_close(File* file);
uint64_t storage_file_size(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);

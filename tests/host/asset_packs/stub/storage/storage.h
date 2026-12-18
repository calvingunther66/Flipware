#pragma once

#include <furi.h>

#define EXT_PATH(x) "/ext/" x
#define INT_PATH(x) "/int/" x

#define RECORD_STORAGE "storage"

typedef struct Storage Storage;
typedef struct File File;

typedef enum {
    FSE_OK,
    FSE_NOT_READY,
    FSE_EXIST,
    FSE_NOT_EXIST,
    FSE_INVALID_PARAMETER,
    FSE_DENIED,
    FSE_INVALID_NAME,
    FSE_INTERNAL,
    FSE_NOT_IMPLEMENTED,
    FSE_ALREADY_OPEN,
} FS_Error;

typedef enum {
    FSF_DIRECTORY = (1 << 0),
} FS_Flags;

typedef enum {
    FSAM_READ = (1 << 0),
    FSAM_WRITE = (1 << 1),
    FSAM_READ_WRITE = FSAM_READ | FSAM_WRITE,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_OPEN_ALWAYS = 2,
    FSOM_OPEN_APPEND = 4,
    FSOM_CREATE_NEW = 8,
    FSOM_CREATE_ALWAYS = 16,
} FS_OpenMode;

typedef struct {
    uint8_t flags;
    uint64_t size;
} FileInfo;

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
uint64_t storage_file_size(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);

bool storage_dir_open(File* file, const char* path);
bool storage_dir_close(File* file);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length);

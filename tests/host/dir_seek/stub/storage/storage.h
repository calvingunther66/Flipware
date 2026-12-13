#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <storage/filesystem_api_defines.h>

#define STORAGE_EXT_PATH_PREFIX "/ext"
#define RECORD_STORAGE          "storage"

typedef struct Storage Storage;
typedef struct File File;

typedef void* FuriThread;
typedef void* FuriThreadId;
typedef int32_t (*FuriThreadCallback)(void* context);

#define FuriFlagWaitAny 0x00000000U
#define FuriFlagError   0x80000000U
#define FuriWaitForever 0xFFFFFFFFU

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_start(FuriThread* thread);
bool furi_thread_join(FuriThread* thread);
void furi_thread_free(FuriThread* thread);
FuriThreadId furi_thread_get_id(FuriThread* thread);
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags);
uint32_t furi_thread_flags_get(void);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
FS_Error storage_file_get_error(File* file);

bool storage_dir_open(File* file, const char* path);
bool storage_dir_close(File* file);
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length);
bool storage_dir_rewind(File* file);
uint32_t storage_dir_tell(File* file);
bool storage_dir_seek(File* file, uint32_t offset);

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo);
FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp);

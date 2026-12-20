#include <strings.h>
#include <core/log.h>
#include <core/memmgr_heap.h>
#include <core/record.h>
#include "storage.h"
#include "storage_i.h" // IWYU pragma: keep
#include "storage_message.h"
#include <toolbox/stream/file_stream.h>
#include <toolbox/dir_walk.h>
#include "toolbox/path.h"

#define MAX_NAME_LENGTH          254
#define FILE_BUFFER_SIZE         512
#define FILE_LARGE_BUFFER_SIZE   4096
#define FILE_BUFFER_HEAP_RESERVE 1024

#define TAG "StorageApi"

static __attribute__((noinline)) void storage_api_send_message(
    Storage* storage,
    StorageCommand command,
    SAData* data,
    SAReturn* return_data) {
    FuriApiLock lock = api_lock_alloc_locked();
    StorageMessage message = {
        .lock = lock,
        .command = command,
        .data = data,
        .return_data = return_data,
    };
    furi_check(
        furi_message_queue_put(storage->message_queue, &message, FuriWaitForever) == FuriStatusOk);
    api_lock_wait_unlock_and_free(lock);
}

#define S_API_PROLOGUE SAReturn return_data

#define S_FILE_API_PROLOGUE           \
    furi_check(file);                 \
    Storage* storage = file->storage; \
    furi_check(storage);

#define S_API_EPILOGUE storage_api_send_message(storage, command, &data, &return_data)

#define S_API_MESSAGE(_command) StorageCommand command = _command

#define S_API_DATA_FILE   \
    SAData data = {       \
        .file = {         \
            .file = file, \
        }};

#define S_RETURN_BOOL    (return_data.bool_value);
#define S_RETURN_UINT16  (return_data.uint16_value);
#define S_RETURN_UINT32  (return_data.uint32_value);
#define S_RETURN_UINT64  (return_data.uint64_value);
#define S_RETURN_ERROR   (return_data.error_value);
#define S_RETURN_CSTRING (return_data.cstring_value);

typedef enum {
    StorageEventFlagFileClose = (1 << 0),
} StorageEventFlag;
/****************** FILE ******************/

static bool storage_file_open_internal(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .fopen = {
            .file = file,
            .path = path,
            .access_mode = access_mode,
            .open_mode = open_mode,
            .thread_id = furi_thread_get_current_id(),
        }};

    file->type = FileTypeOpenFile;

    S_API_MESSAGE(StorageCommandFileOpen);
    S_API_EPILOGUE;

    return S_RETURN_BOOL;
}

static void storage_file_close_callback(const void* message, void* context) {
    const StorageEvent* storage_event = message;

    if(storage_event->type == StorageEventTypeFileClose ||
       storage_event->type == StorageEventTypeDirClose) {
        furi_assert(context);
        FuriEventFlag* event = context;
        furi_event_flag_set(event, StorageEventFlagFileClose);
    }
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    furi_check(file);

    bool result = storage_file_open_internal(file, path, access_mode, open_mode);

    if(!result && file->error_id == FSE_ALREADY_OPEN) {
        FuriEventFlag* event = furi_event_flag_alloc();
        FuriPubSubSubscription* subscription = furi_pubsub_subscribe(
            storage_get_pubsub(file->storage), storage_file_close_callback, event);

        do {
            result = storage_file_open_internal(file, path, access_mode, open_mode);

            if(!result && file->error_id == FSE_ALREADY_OPEN) {
                furi_event_flag_wait(
                    event, StorageEventFlagFileClose, FuriFlagWaitAny, FuriWaitForever);
            } else {
                break;
            }
        } while(true);

        furi_pubsub_unsubscribe(storage_get_pubsub(file->storage), subscription);
        furi_event_flag_free(event);
    }

    FURI_LOG_T(
        TAG,
        "File %p - %p open (%s)",
        (void*)((uint32_t)file - SRAM_BASE),
        (void*)(file->file_id - SRAM_BASE),
        path);

    return result;
}

bool storage_file_close(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandFileClose);
    S_API_EPILOGUE;

    FURI_LOG_T(
        TAG,
        "File %p - %p closed",
        (void*)((uint32_t)file - SRAM_BASE),
        (void*)(file->file_id - SRAM_BASE));
    file->type = FileTypeClosed;

    return S_RETURN_BOOL;
}

static uint16_t storage_file_read_underlying(File* file, void* buff, uint16_t bytes_to_read) {
    if(bytes_to_read == 0) {
        return 0;
    }

    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .fread = {
            .file = file,
            .buff = buff,
            .bytes_to_read = bytes_to_read,
        }};

    S_API_MESSAGE(StorageCommandFileRead);
    S_API_EPILOGUE;
    return S_RETURN_UINT16;
}

static uint16_t
    storage_file_write_underlying(File* file, const void* buff, uint16_t bytes_to_write) {
    if(bytes_to_write == 0) {
        return 0;
    }

    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .fwrite = {
            .file = file,
            .buff = buff,
            .bytes_to_write = bytes_to_write,
        }};

    S_API_MESSAGE(StorageCommandFileWrite);
    S_API_EPILOGUE;
    return S_RETURN_UINT16;
}

size_t storage_file_read(File* file, void* buff, size_t to_read) {
    size_t total = 0;

    const size_t max_chunk = UINT16_MAX;
    do {
        const size_t chunk = MIN((to_read - total), max_chunk);
        size_t read = storage_file_read_underlying(file, buff + total, chunk);
        total += read;

        if(storage_file_get_error(file) != FSE_OK || read != chunk) {
            break;
        }
    } while(total != to_read);

    return total;
}

size_t storage_file_write(File* file, const void* buff, size_t to_write) {
    furi_check(file);

    size_t total = 0;

    const size_t max_chunk = UINT16_MAX;
    do {
        const size_t chunk = MIN((to_write - total), max_chunk);
        size_t written = storage_file_write_underlying(file, buff + total, chunk);
        total += written;

        if(storage_file_get_error(file) != FSE_OK || written != chunk) {
            break;
        }
    } while(total != to_write);

    return total;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .fseek = {
            .file = file,
            .offset = offset,
            .from_start = from_start,
        }};

    S_API_MESSAGE(StorageCommandFileSeek);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

uint64_t storage_file_tell(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandFileTell);
    S_API_EPILOGUE;
    return S_RETURN_UINT64;
}

bool storage_file_expand(File* file, uint64_t size) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .fexpand = {
            .file = file,
            .size = size,
        }};

    S_API_MESSAGE(StorageCommandFileExpand);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

bool storage_file_truncate(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandFileTruncate);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

uint64_t storage_file_size(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandFileSize);
    S_API_EPILOGUE;
    return S_RETURN_UINT64;
}

bool storage_file_sync(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandFileSync);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

bool storage_file_eof(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandFileEof);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

bool storage_file_exists(Storage* storage, const char* path) {
    furi_check(storage);

    bool exist = false;
    FileInfo fileinfo;
    FS_Error error = storage_common_stat(storage, path, &fileinfo);

    if(error == FSE_OK && !file_info_is_dir(&fileinfo)) {
        exist = true;
    }

    return exist;
}

bool storage_file_copy_to_file(File* source, File* destination, size_t size) {
    furi_check(source);
    furi_check(destination);

    size_t buffer_size = FILE_BUFFER_SIZE;
    if(size > FILE_BUFFER_SIZE &&
       memmgr_heap_get_max_free_block() >= FILE_LARGE_BUFFER_SIZE + FILE_BUFFER_HEAP_RESERVE) {
        buffer_size = FILE_LARGE_BUFFER_SIZE;
    }

    uint8_t* buffer = malloc(buffer_size);

    while(size) {
        size_t read_size = size > buffer_size ? buffer_size : size;
        if(storage_file_read(source, buffer, read_size) != read_size) {
            break;
        }

        if(storage_file_write(destination, buffer, read_size) != read_size) {
            break;
        }

        size -= read_size;
    }

    free(buffer);
    return size == 0;
}

/****************** DIR ******************/

static bool storage_dir_open_internal(File* file, const char* path) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .dopen = {
            .file = file,
            .path = path,
            .thread_id = furi_thread_get_current_id(),
        }};

    file->type = FileTypeOpenDir;

    S_API_MESSAGE(StorageCommandDirOpen);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

bool storage_dir_open(File* file, const char* path) {
    furi_check(file);

    bool result = storage_dir_open_internal(file, path);

    if(!result && file->error_id == FSE_ALREADY_OPEN) {
        FuriEventFlag* event = furi_event_flag_alloc();
        FuriPubSubSubscription* subscription = furi_pubsub_subscribe(
            storage_get_pubsub(file->storage), storage_file_close_callback, event);

        do {
            result = storage_dir_open_internal(file, path);

            if(!result && file->error_id == FSE_ALREADY_OPEN) {
                furi_event_flag_wait(
                    event, StorageEventFlagFileClose, FuriFlagWaitAny, FuriWaitForever);
            } else {
                break;
            }
        } while(true);

        furi_pubsub_unsubscribe(storage_get_pubsub(file->storage), subscription);
        furi_event_flag_free(event);
    }

    FURI_LOG_T(
        TAG,
        "Dir %p - %p open (%s)",
        (void*)((uint32_t)file - SRAM_BASE),
        (void*)(file->file_id - SRAM_BASE),
        path);

    return result;
}

bool storage_dir_close(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandDirClose);
    S_API_EPILOGUE;

    FURI_LOG_T(
        TAG,
        "Dir %p - %p closed",
        (void*)((uint32_t)file - SRAM_BASE),
        (void*)(file->file_id - SRAM_BASE));

    file->type = FileTypeClosed;

    return S_RETURN_BOOL;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .dread = {
            .file = file,
            .fileinfo = fileinfo,
            .name = name,
            .name_length = name_length,
        }};

    S_API_MESSAGE(StorageCommandDirRead);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

bool storage_dir_rewind(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandDirRewind);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

uint32_t storage_dir_tell(File* file) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;
    S_API_DATA_FILE;
    S_API_MESSAGE(StorageCommandDirTell);
    S_API_EPILOGUE;
    return S_RETURN_UINT32;
}

bool storage_dir_seek(File* file, uint32_t offset) {
    S_FILE_API_PROLOGUE;
    S_API_PROLOGUE;

    SAData data = {
        .dseek = {
            .file = file,
            .offset = offset,
        }};

    S_API_MESSAGE(StorageCommandDirSeek);
    S_API_EPILOGUE;
    return S_RETURN_BOOL;
}

bool storage_dir_exists(Storage* storage, const char* path) {
    furi_check(storage);

    bool exist = false;
    FileInfo fileinfo;
    FS_Error error = storage_common_stat(storage, path, &fileinfo);

    if(error == FSE_OK && file_info_is_dir(&fileinfo)) {
        exist = true;
    }

    return exist;
}
/****************** COMMON ******************/

FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp) {
    furi_check(storage);
    S_API_PROLOGUE;

    SAData data = {
        .ctimestamp = {
            .path = path,
            .timestamp = timestamp,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonTimestamp);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {
        .cstat = {
            .path = path,
            .fileinfo = fileinfo,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonStat);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {
        .path = {
            .path = path,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonRemove);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    furi_check(storage);
    FS_Error error;

    do {
        if(!storage_common_exists(storage, old_path)) {
            error = FSE_NOT_EXIST;
            break;
        }

        const bool equivalent = storage_common_equivalent_path(storage, old_path, new_path);

        if(storage_dir_exists(storage, old_path)) {
            // Cannot overwrite a file with a directory
            if(storage_file_exists(storage, new_path)) {
                error = FSE_INVALID_NAME;
                break;
            }

            // Cannot rename a directory to itself or to a nested directory
            if(storage_common_is_subdir(storage, old_path, new_path)) {
                error = FSE_INVALID_NAME;
                break;
            }

            // Renaming a regular file to the exact same path does nothing and always succeeds
        } else if(strcmp(old_path, new_path) == 0) {
            error = FSE_OK;
            break;
        }

        if(!equivalent && storage_file_exists(storage, new_path)) {
            storage_common_remove(storage, new_path);
        }

        S_API_PROLOGUE;
        SAData data = {
            .rename = {
                .old = old_path,
                .new = new_path,
                .thread_id = furi_thread_get_current_id(),
            }};

        S_API_MESSAGE(StorageCommandCommonRename);
        S_API_EPILOGUE;
        error = S_RETURN_ERROR;

        if(error == FSE_NOT_IMPLEMENTED) {
            // Different filesystems, use copy + remove
            error = storage_common_copy(storage, old_path, new_path);
            if(error != FSE_OK) {
                break;
            }

            if(!storage_simply_remove_recursive(storage, old_path)) {
                error = FSE_INTERNAL;
            }
        }
    } while(false);

    return error;
}

FS_Error storage_common_rename_safe(Storage* storage, const char* old_path, const char* new_path) {
    furi_check(storage);
    FS_Error error;

    do {
        if(!storage_common_exists(storage, old_path)) {
            error = FSE_NOT_EXIST;
            break;
        }

        const bool equivalent = storage_common_equivalent_path(storage, old_path, new_path);

        if(!equivalent && storage_common_exists(storage, new_path)) {
            error = FSE_EXIST;
            break;
        }

        if(storage_dir_exists(storage, old_path)) {
            // Cannot rename a directory to itself or to a nested directory
            if(storage_common_is_subdir(storage, old_path, new_path)) {
                error = FSE_INVALID_NAME;
                break;
            }

            // Renaming a regular file to the exact same path does nothing and always succeeds
        } else if(strcmp(old_path, new_path) == 0) {
            error = FSE_OK;
            break;
        }

        S_API_PROLOGUE;
        SAData data = {
            .rename = {
                .old = old_path,
                .new = new_path,
                .thread_id = furi_thread_get_current_id(),
            }};

        S_API_MESSAGE(StorageCommandCommonRename);
        S_API_EPILOGUE;
        error = S_RETURN_ERROR;

        if(error == FSE_NOT_IMPLEMENTED) {
            // Different filesystems, use copy + remove
            error = storage_common_copy(storage, old_path, new_path);
            if(error != FSE_OK) {
                break;
            }

            if(!storage_simply_remove_recursive(storage, old_path)) {
                error = FSE_INTERNAL;
            }
        }
    } while(false);

    return error;
}

static FS_Error
    storage_copy_recursive(Storage* storage, const char* old_path, const char* new_path) {
    if(storage_common_is_subdir(storage, old_path, new_path)) {
        return FSE_INVALID_NAME;
    }

    FS_Error error = storage_common_mkdir(storage, new_path);
    DirWalk* dir_walk = dir_walk_alloc(storage);
    FuriString* path;
    FuriString* tmp_new_path;
    FuriString* tmp_old_path;
    FileInfo fileinfo;
    path = furi_string_alloc();
    tmp_new_path = furi_string_alloc();
    tmp_old_path = furi_string_alloc();

    do {
        if(error != FSE_OK) break;

        if(!dir_walk_open(dir_walk, old_path)) {
            error = dir_walk_get_error(dir_walk);
            break;
        }

        while(1) {
            DirWalkResult res = dir_walk_read(dir_walk, path, &fileinfo);

            if(res == DirWalkError) {
                error = dir_walk_get_error(dir_walk);
                break;
            } else if(res == DirWalkLast) {
                break;
            } else {
                furi_string_set(tmp_old_path, path);
                furi_string_right(path, strlen(old_path));
                furi_string_printf(tmp_new_path, "%s%s", new_path, furi_string_get_cstr(path));

                if(file_info_is_dir(&fileinfo)) {
                    error = storage_common_mkdir(storage, furi_string_get_cstr(tmp_new_path));
                } else {
                    error = storage_common_copy(
                        storage,
                        furi_string_get_cstr(tmp_old_path),
                        furi_string_get_cstr(tmp_new_path));
                }

                if(error != FSE_OK) break;
            }
        }

    } while(false);

    furi_string_free(tmp_new_path);
    furi_string_free(tmp_old_path);
    furi_string_free(path);
    dir_walk_free(dir_walk);
    return error;
}

FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path) {
    furi_check(storage);

    FS_Error error;

    FileInfo fileinfo;
    error = storage_common_stat(storage, old_path, &fileinfo);

    if(error == FSE_OK) {
        if(file_info_is_dir(&fileinfo)) {
            error = storage_copy_recursive(storage, old_path, new_path);
        } else {
            Stream* stream_from = file_stream_alloc(storage);
            Stream* stream_to = file_stream_alloc(storage);

            do {
                if(!file_stream_open(stream_from, old_path, FSAM_READ, FSOM_OPEN_EXISTING)) break;
                if(!file_stream_open(stream_to, new_path, FSAM_WRITE, FSOM_CREATE_NEW)) break;
                stream_copy_full(stream_from, stream_to);
            } while(false);

            error = file_stream_get_error(stream_from);
            if(error == FSE_OK) {
                error = file_stream_get_error(stream_to);
            }

            stream_free(stream_from);
            stream_free(stream_to);
        }
    }

    return error;
}

static FS_Error _storage_common_merge(Storage*, const char*, const char*, bool);

static FS_Error storage_merge_recursive(
    Storage* storage,
    const char* old_path,
    const char* new_path,
    bool copy) {
    FS_Error error = FSE_OK;
    DirWalk* dir_walk = dir_walk_alloc(storage);
    FuriString *path, *file_basename, *tmp_new_path;
    FileInfo fileinfo;
    path = furi_string_alloc();
    file_basename = furi_string_alloc();
    tmp_new_path = furi_string_alloc();

    do {
        if(!storage_simply_mkdir(storage, new_path)) break;

        dir_walk_set_recursive(dir_walk, false);
        if(!dir_walk_open(dir_walk, old_path)) {
            error = dir_walk_get_error(dir_walk);
            break;
        }

        while(1) {
            DirWalkResult res = dir_walk_read(dir_walk, path, &fileinfo);

            if(res == DirWalkError) {
                error = dir_walk_get_error(dir_walk);
                break;
            } else if(res == DirWalkLast) {
                break;
            } else {
                path_extract_basename(furi_string_get_cstr(path), file_basename);
                path_concat(new_path, furi_string_get_cstr(file_basename), tmp_new_path);

                if(file_info_is_dir(&fileinfo)) {
                    if(storage_common_stat(
                           storage, furi_string_get_cstr(tmp_new_path), &fileinfo) == FSE_OK) {
                        if(file_info_is_dir(&fileinfo)) {
                            error =
                                storage_common_mkdir(storage, furi_string_get_cstr(tmp_new_path));
                            if(error != FSE_OK && error != FSE_EXIST) {
                                break;
                            }
                        }
                    }
                }
                error = _storage_common_merge(
                    storage, furi_string_get_cstr(path), furi_string_get_cstr(tmp_new_path), copy);

                if(error != FSE_OK) {
                    break;
                }
            }
        }

    } while(false);

    furi_string_free(tmp_new_path);
    furi_string_free(file_basename);
    furi_string_free(path);
    dir_walk_free(dir_walk);
    return error;
}

static FS_Error
    _storage_common_merge(Storage* storage, const char* old_path, const char* new_path, bool copy) {
    furi_check(storage);

    FS_Error error;
    const char* new_path_tmp = NULL;
    FuriString* new_path_next = NULL;
    new_path_next = furi_string_alloc();

    FileInfo fileinfo;
    error = storage_common_stat(storage, old_path, &fileinfo);

    if(error == FSE_OK) {
        if(file_info_is_dir(&fileinfo)) {
            if(!copy) {
                error = storage_common_rename_safe(storage, old_path, new_path);
            }
            if(copy || error != FSE_OK) {
                error = storage_merge_recursive(storage, old_path, new_path, copy);
            }
        } else {
            error = storage_common_stat(storage, new_path, &fileinfo);
            if(error == FSE_OK) {
                furi_string_set(new_path_next, new_path);
                FuriString* dir_path = furi_string_alloc();
                FuriString* filename = furi_string_alloc();
                FuriString* file_ext = furi_string_alloc();

                path_extract_filename(new_path_next, filename, true);
                path_extract_dirname(new_path, dir_path);
                path_extract_ext_str(new_path_next, file_ext);

                storage_get_next_filename(
                    storage,
                    furi_string_get_cstr(dir_path),
                    furi_string_get_cstr(filename),
                    furi_string_get_cstr(file_ext),
                    new_path_next,
                    255);
                furi_string_cat_printf(
                    dir_path,
                    "/%s%s",
                    furi_string_get_cstr(new_path_next),
                    furi_string_get_cstr(file_ext));
                furi_string_set(new_path_next, dir_path);

                furi_string_free(dir_path);
                furi_string_free(filename);
                furi_string_free(file_ext);
                new_path_tmp = furi_string_get_cstr(new_path_next);
            } else {
                new_path_tmp = new_path;
            }
            if(copy) {
                Stream* stream_from = file_stream_alloc(storage);
                Stream* stream_to = file_stream_alloc(storage);

                do {
                    if(!file_stream_open(stream_from, old_path, FSAM_READ, FSOM_OPEN_EXISTING))
                        break;
                    if(!file_stream_open(stream_to, new_path_tmp, FSAM_WRITE, FSOM_CREATE_NEW))
                        break;
                    stream_copy_full(stream_from, stream_to);
                } while(false);

                error = file_stream_get_error(stream_from);
                if(error == FSE_OK) {
                    error = file_stream_get_error(stream_to);
                }

                stream_free(stream_from);
                stream_free(stream_to);
            } else {
                error = storage_common_rename_safe(storage, old_path, new_path_tmp);
            }
        }
    }

    furi_string_free(new_path_next);

    return error;
}

FS_Error storage_common_merge(Storage* storage, const char* old_path, const char* new_path) {
    return _storage_common_merge(storage, old_path, new_path, true);
}

FS_Error storage_common_mkdir(Storage* storage, const char* path) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {
        .path = {
            .path = path,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonMkDir);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_common_fs_info(
    Storage* storage,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space) {
    furi_check(storage);

    S_API_PROLOGUE;

    SAData data = {
        .cfsinfo = {
            .fs_path = fs_path,
            .total_space = total_space,
            .free_space = free_space,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonFSInfo);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

void storage_common_resolve_path_and_ensure_app_directory(Storage* storage, FuriString* path) {
    furi_check(storage);

    S_API_PROLOGUE;

    SAData data = {
        .cresolvepath = {
            .path = path,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonResolvePath);
    S_API_EPILOGUE;
}

FS_Error storage_common_migrate(Storage* storage, const char* source, const char* dest) {
    furi_check(storage);

    if(!storage_common_exists(storage, source)) {
        return FSE_OK;
    }

    FS_Error error = _storage_common_merge(storage, source, dest, false);

    if(error == FSE_OK) {
        storage_simply_remove_recursive(storage, source);
    }

    return error;
}

bool storage_common_exists(Storage* storage, const char* path) {
    furi_check(storage);

    FileInfo file_info;
    return storage_common_stat(storage, path, &file_info) == FSE_OK;
}

static bool storage_internal_equivalent_path(
    Storage* storage,
    const char* path1,
    const char* path2,
    bool check_subdir) {
    furi_check(storage);

    S_API_PROLOGUE;

    SAData data = {
        .cequivpath = {
            .path1 = path1,
            .path2 = path2,
            .check_subdir = check_subdir,
            .thread_id = furi_thread_get_current_id(),
        }};

    S_API_MESSAGE(StorageCommandCommonEquivalentPath);
    S_API_EPILOGUE;

    return S_RETURN_BOOL;
}

bool storage_common_equivalent_path(Storage* storage, const char* path1, const char* path2) {
    return storage_internal_equivalent_path(storage, path1, path2, false);
}

bool storage_common_is_subdir(Storage* storage, const char* parent, const char* child) {
    return storage_internal_equivalent_path(storage, parent, child, true);
}

/****************** ERROR ******************/

const char* storage_error_get_desc(FS_Error error_id) {
    return filesystem_api_error_get_desc(error_id);
}

FS_Error storage_file_get_error(File* file) {
    furi_check(file);
    return file->error_id;
}

int32_t storage_file_get_internal_error(File* file) {
    furi_check(file);
    return file->internal_error_id;
}

const char* storage_file_get_error_desc(File* file) {
    furi_check(file);
    return filesystem_api_error_get_desc(file->error_id);
}

/****************** Raw SD API ******************/

FS_Error storage_sd_format(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandSDFormat);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_sd_unmount(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandSDUnmount);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_sd_mount(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandSDMount);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_sd_info(Storage* storage, SDInfo* info) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {
        .sdinfo = {
            .info = info,
        }};
    S_API_MESSAGE(StorageCommandSDInfo);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_sd_status(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandSDStatus);
    S_API_EPILOGUE;
    return S_RETURN_ERROR;
}

FS_Error storage_virtual_init(Storage* storage, File* image) {
    furi_check(storage);
    furi_check(image);

    S_API_PROLOGUE;
    SAData data = {
        .virtualinit = {
            .image = image,
        }};
    S_API_MESSAGE(StorageCommandVirtualInit);
    S_API_EPILOGUE;
    FS_Error error = S_RETURN_ERROR;

    FURI_LOG_T(
        TAG,
        "VirtualInit %p - %p %s",
        (void*)((uint32_t)image - SRAM_BASE),
        (void*)(image->file_id - SRAM_BASE),
        storage_error_get_desc(error));

    return error;
}

FS_Error storage_virtual_format(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandVirtualFormat);
    S_API_EPILOGUE;
    FS_Error error = S_RETURN_ERROR;

    FURI_LOG_T(TAG, "VirtualFormat %s", storage_error_get_desc(error));

    return error;
}

FS_Error storage_virtual_mount(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandVirtualMount);
    S_API_EPILOGUE;
    FS_Error error = S_RETURN_ERROR;

    FURI_LOG_T(TAG, "VirtualMount %s", storage_error_get_desc(error));

    return error;
}

FS_Error storage_virtual_unmount(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandVirtualUnmount);
    S_API_EPILOGUE;
    FS_Error error = S_RETURN_ERROR;

    FURI_LOG_T(TAG, "VirtualUnmount %s", storage_error_get_desc(error));

    return error;
}

FS_Error storage_virtual_quit(Storage* storage) {
    furi_check(storage);

    S_API_PROLOGUE;
    SAData data = {};
    S_API_MESSAGE(StorageCommandVirtualQuit);
    S_API_EPILOGUE;
    FS_Error error = S_RETURN_ERROR;

    FURI_LOG_T(TAG, "VirtualQuit %s", storage_error_get_desc(error));

    return error;
}

File* storage_file_alloc(Storage* storage) {
    furi_check(storage);

    File* file = malloc(sizeof(File));
    file->type = FileTypeClosed;
    file->storage = storage;

    FURI_LOG_T(TAG, "File/Dir %p alloc", (void*)((uint32_t)file - SRAM_BASE));

    return file;
}

bool storage_file_is_open(File* file) {
    furi_check(file);
    return file->type != FileTypeClosed;
}

bool storage_file_is_dir(File* file) {
    furi_check(file);
    return file->type == FileTypeOpenDir;
}

void storage_file_free(File* file) {
    furi_check(file);

    if(storage_file_is_open(file)) {
        if(storage_file_is_dir(file)) {
            storage_dir_close(file);
        } else {
            storage_file_close(file);
        }
    }

    FURI_LOG_T(TAG, "File/Dir %p free", (void*)((uint32_t)file - SRAM_BASE));
    free(file);
}

FuriPubSub* storage_get_pubsub(Storage* storage) {
    furi_check(storage);
    return storage->pubsub;
}

bool storage_simply_remove_recursive(Storage* storage, const char* path) {
    furi_check(storage);
    furi_check(path);
    FileInfo fileinfo;
    bool result = false;
    FuriString* fullname;
    FuriString* cur_dir;

    if(storage_simply_remove(storage, path)) {
        return true;
    }

    char* name = malloc(MAX_NAME_LENGTH); //-V799
    File* dir = storage_file_alloc(storage);
    cur_dir = furi_string_alloc_set(path);
    bool go_deeper = false;

    while(1) {
        if(!storage_dir_open(dir, furi_string_get_cstr(cur_dir))) {
            storage_dir_close(dir);
            break;
        }

        while(storage_dir_read(dir, &fileinfo, name, MAX_NAME_LENGTH)) {
            if(file_info_is_dir(&fileinfo)) {
                furi_string_cat_printf(cur_dir, "/%s", name); //-V576
                go_deeper = true;
                break;
            }

            fullname = furi_string_alloc_printf("%s/%s", furi_string_get_cstr(cur_dir), name);
            FS_Error error = storage_common_remove(storage, furi_string_get_cstr(fullname));
            furi_check(error == FSE_OK);
            furi_string_free(fullname);
        }
        storage_dir_close(dir);

        if(go_deeper) {
            go_deeper = false;
            continue;
        }

        FS_Error error = storage_common_remove(storage, furi_string_get_cstr(cur_dir));
        furi_check(error == FSE_OK);

        if(furi_string_cmp(cur_dir, path)) {
            size_t last_char = furi_string_search_rchar(cur_dir, '/');
            furi_assert(last_char != FURI_STRING_FAILURE);
            furi_string_left(cur_dir, last_char);
        } else {
            result = true;
            break;
        }
    }

    storage_file_free(dir);
    furi_string_free(cur_dir);
    free(name);
    return result;
} //-V773

bool storage_simply_remove(Storage* storage, const char* path) {
    furi_check(storage);

    FS_Error result;
    result = storage_common_remove(storage, path);
    return result == FSE_OK || result == FSE_NOT_EXIST;
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    furi_check(storage);

    FS_Error result;
    result = storage_common_mkdir(storage, path);
    return result == FSE_OK || result == FSE_EXIST;
}

void storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    FuriString* nextfilename,
    uint8_t max_len) {
    furi_check(storage);

    const size_t filename_len = strlen(filename);
    if(max_len <= filename_len) {
        furi_string_set(nextfilename, filename);
        return;
    }

    File* dir = storage_file_alloc(storage);
    if(!storage_dir_open(dir, dirname)) {
        storage_file_free(dir);
        furi_string_set(nextfilename, filename);
        return;
    }

    FuriString* probe_a = furi_string_alloc_printf("%s/a", dirname);
    FuriString* probe_A = furi_string_alloc_printf("%s/A", dirname);
    const bool case_insensitive = storage_common_equivalent_path(
        storage, furi_string_get_cstr(probe_a), furi_string_get_cstr(probe_A));
    furi_string_free(probe_a);
    furi_string_free(probe_A);

    int (*const cmp_fn)(const char*, const char*, size_t) = case_insensitive ? strncasecmp :
                                                                               strncmp;

    const size_t ext_len = strlen(fileextension);
    const size_t min_len = filename_len + ext_len;
    uint8_t used[32] = {0};
    char name[256];

    while(storage_dir_read(dir, NULL, name, sizeof(name))) {
        const size_t name_len = strlen(name);
        if(name_len < min_len || cmp_fn(name, filename, filename_len) != 0 ||
           cmp_fn(name + name_len - ext_len, fileextension, ext_len) != 0) {
            continue;
        }

        const size_t num_len = name_len - min_len;
        if(num_len == 0) {
            used[0] |= 1u;
        } else if(num_len <= 3) {
            const char* num_str = name + filename_len;
            if(num_str[0] != '0') {
                uint32_t val = 0;
                for(size_t i = 0; i < num_len; i++) {
                    const uint32_t d = (uint32_t)(unsigned char)num_str[i] - '0';
                    if(d > 9u) {
                        val = 256u;
                        break;
                    }
                    val = val * 10u + d;
                }
                if(val <= 255u) {
                    used[val >> 3] |= (uint8_t)(1u << (val & 7u));
                }
            }
        }
    }

    storage_dir_close(dir);
    storage_file_free(dir);

    uint32_t num = 0;
    while(num < 256u && (used[num >> 3] & (1u << (num & 7u)))) {
        num++;
    }

    if(num == 256u) {
        FuriString* temp_str = furi_string_alloc();
        do {
            furi_string_printf(
                temp_str, "%s/%s%lu%s", dirname, filename, (unsigned long)num, fileextension);
            if(storage_common_stat(storage, furi_string_get_cstr(temp_str), NULL) != FSE_OK) {
                break;
            }
            num++;
        } while(true);
        furi_string_free(temp_str);
    }

    if(num > 0) {
        furi_string_printf(nextfilename, "%s%lu", filename, (unsigned long)num);
    } else {
        furi_string_set(nextfilename, filename);
    }
}

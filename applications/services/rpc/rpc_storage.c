#include <core/common_defines.h>
#include <core/memmgr.h>
#include <core/memmgr_heap.h>
#include <core/record.h>
#include <rpc/rpc.h>
#include <rpc/rpc_i.h>
#include <storage/filesystem_api_defines.h>
#include <storage/storage.h>
#include <lib/toolbox/md5_calc.h>
#include <lib/toolbox/path.h>
#include <update_util/int_backup.h>
#include <toolbox/tar/tar_archive.h>

#include <pb_decode.h>
#include <storage.pb.h>
#include <flipper.pb.h>

#define TAG "RpcStorage"

#define MAX_NAME_LENGTH 254

static const size_t MAX_DATA_SIZE = 512;
static const size_t STAGING_BUFFER_SIZE = 4096;
static const size_t STAGING_HEAP_RESERVE = 1024;

typedef enum {
    RpcStorageStateIdle = 0,
    RpcStorageStateWriting,
} RpcStorageState;

typedef struct {
    RpcSession* session;
    Storage* api;
    File* file;
    uint8_t* write_buffer;
    size_t write_buffer_used;
    RpcStorageState state;
    uint32_t current_command_id;
} RpcStorageSystem;

static RpcStorageStats rpc_storage_stats = {0};

void rpc_system_storage_get_stats(RpcStorageStats* stats) {
    furi_assert(stats);
    stats->read_calls = __atomic_load_n(&rpc_storage_stats.read_calls, __ATOMIC_RELAXED);
    stats->write_calls = __atomic_load_n(&rpc_storage_stats.write_calls, __ATOMIC_RELAXED);
    stats->read_bytes = __atomic_load_n(&rpc_storage_stats.read_bytes, __ATOMIC_RELAXED);
    stats->write_bytes = __atomic_load_n(&rpc_storage_stats.write_bytes, __ATOMIC_RELAXED);
}

void rpc_system_storage_reset_stats(void) {
    __atomic_store_n(&rpc_storage_stats.read_calls, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rpc_storage_stats.write_calls, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rpc_storage_stats.read_bytes, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rpc_storage_stats.write_bytes, 0, __ATOMIC_RELAXED);
}

static uint8_t* rpc_system_storage_alloc_staging_buffer(void) {
    if(memmgr_heap_get_max_free_block() < STAGING_BUFFER_SIZE + STAGING_HEAP_RESERVE) {
        return NULL;
    }
    return malloc(STAGING_BUFFER_SIZE);
}

static size_t rpc_system_storage_file_read(File* file, void* buffer, size_t size) {
    size_t bytes_read = storage_file_read(file, buffer, size);
    __atomic_fetch_add(&rpc_storage_stats.read_calls, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&rpc_storage_stats.read_bytes, bytes_read, __ATOMIC_RELAXED);
    return bytes_read;
}

static size_t rpc_system_storage_file_write(File* file, const void* buffer, size_t size) {
    size_t bytes_written = storage_file_write(file, buffer, size);
    __atomic_fetch_add(&rpc_storage_stats.write_calls, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&rpc_storage_stats.write_bytes, bytes_written, __ATOMIC_RELAXED);
    return bytes_written;
}

static bool rpc_system_storage_write_flush(RpcStorageSystem* rpc_storage) {
    if(rpc_storage->write_buffer_used == 0) {
        return true;
    }
    size_t to_write = rpc_storage->write_buffer_used;
    size_t written =
        rpc_system_storage_file_write(rpc_storage->file, rpc_storage->write_buffer, to_write);
    rpc_storage->write_buffer_used = 0;
    return (written == to_write);
}

static void rpc_system_storage_reset_state(
    RpcStorageSystem* rpc_storage,
    RpcSession* session,
    bool send_error) {
    furi_assert(rpc_storage);
    furi_assert(session);

    if(rpc_storage->state != RpcStorageStateIdle) {
        if(send_error) {
            rpc_send_and_release_empty(
                session,
                rpc_storage->current_command_id,
                PB_CommandStatus_ERROR_CONTINUOUS_COMMAND_INTERRUPTED);
        }

        if(rpc_storage->state == RpcStorageStateWriting) {
            if(rpc_storage->write_buffer) {
                free(rpc_storage->write_buffer);
                rpc_storage->write_buffer = NULL;
            }
            rpc_storage->write_buffer_used = 0;
            storage_file_close(rpc_storage->file);
            storage_file_free(rpc_storage->file);
            rpc_storage->file = NULL;
        }

        rpc_storage->state = RpcStorageStateIdle;
    }
}

PB_CommandStatus rpc_system_storage_get_error(FS_Error fs_error) {
    PB_CommandStatus pb_error;
    switch(fs_error) {
    case FSE_OK:
        pb_error = PB_CommandStatus_OK;
        break;
    case FSE_INVALID_NAME:
        pb_error = PB_CommandStatus_ERROR_STORAGE_INVALID_NAME;
        break;
    case FSE_INVALID_PARAMETER:
        pb_error = PB_CommandStatus_ERROR_STORAGE_INVALID_PARAMETER;
        break;
    case FSE_INTERNAL:
        pb_error = PB_CommandStatus_ERROR_STORAGE_INTERNAL;
        break;
    case FSE_ALREADY_OPEN:
        pb_error = PB_CommandStatus_ERROR_STORAGE_ALREADY_OPEN;
        break;
    case FSE_DENIED:
        pb_error = PB_CommandStatus_ERROR_STORAGE_DENIED;
        break;
    case FSE_EXIST:
        pb_error = PB_CommandStatus_ERROR_STORAGE_EXIST;
        break;
    case FSE_NOT_EXIST:
        pb_error = PB_CommandStatus_ERROR_STORAGE_NOT_EXIST;
        break;
    case FSE_NOT_READY:
        pb_error = PB_CommandStatus_ERROR_STORAGE_NOT_READY;
        break;
    case FSE_NOT_IMPLEMENTED:
        pb_error = PB_CommandStatus_ERROR_STORAGE_NOT_IMPLEMENTED;
        break;
    default:
        pb_error = PB_CommandStatus_ERROR;
        break;
    }

    return pb_error;
}

static PB_CommandStatus rpc_system_storage_get_file_error(File* file) {
    return rpc_system_storage_get_error(storage_file_get_error(file));
}

static void rpc_system_storage_info_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);
    furi_assert(request->which_content == PB_Main_storage_info_request_tag);

    FURI_LOG_D(TAG, "Info");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    // A request with no path has a NULL one: refuse it instead of passing it on.
    if(!request->content.storage_info_request.path) {
        rpc_send_and_release_empty(
            session, request->command_id, PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        return;
    }

    PB_Main* response = malloc(sizeof(PB_Main));
    response->command_id = request->command_id;

    FS_Error error = storage_common_fs_info(
        rpc_storage->api,
        request->content.storage_info_request.path,
        &response->content.storage_info_response.total_space,
        &response->content.storage_info_response.free_space);

    response->command_status = rpc_system_storage_get_error(error);
    if(error == FSE_OK) {
        response->which_content = PB_Main_storage_info_response_tag;
    } else {
        response->which_content = PB_Main_empty_tag;
    }

    rpc_send_and_release(session, response);
    free(response);
}

static void rpc_system_storage_timestamp_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);
    furi_assert(request->which_content == PB_Main_storage_timestamp_request_tag);

    FURI_LOG_D(TAG, "Timestamp");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    if(!request->content.storage_timestamp_request.path) {
        rpc_send_and_release_empty(
            session, request->command_id, PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        return;
    }

    PB_Main* response = malloc(sizeof(PB_Main));
    response->command_id = request->command_id;

    const char* path = request->content.storage_timestamp_request.path;
    uint32_t timestamp = 0;
    FS_Error error = storage_common_timestamp(rpc_storage->api, path, &timestamp);

    response->command_status = rpc_system_storage_get_error(error);
    response->which_content = PB_Main_empty_tag;

    if(error == FSE_OK) {
        response->which_content = PB_Main_storage_timestamp_response_tag;
        response->content.storage_timestamp_response.timestamp = timestamp;
    }

    rpc_send_and_release(session, response);
    free(response);
}

static void rpc_system_storage_stat_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);
    furi_assert(request->which_content == PB_Main_storage_stat_request_tag);

    FURI_LOG_D(TAG, "Stat");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    if(!request->content.storage_stat_request.path) {
        rpc_send_and_release_empty(
            session, request->command_id, PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        return;
    }

    PB_Main* response = malloc(sizeof(PB_Main));
    response->command_id = request->command_id;

    const char* path = request->content.storage_stat_request.path;
    FileInfo fileinfo;
    FS_Error error = storage_common_stat(rpc_storage->api, path, &fileinfo);

    response->command_status = rpc_system_storage_get_error(error);
    response->which_content = PB_Main_empty_tag;

    if(error == FSE_OK) {
        response->which_content = PB_Main_storage_stat_response_tag;
        response->content.storage_stat_response.has_file = true;
        response->content.storage_stat_response.file.type = file_info_is_dir(&fileinfo) ?
                                                                PB_Storage_File_FileType_DIR :
                                                                PB_Storage_File_FileType_FILE;
        response->content.storage_stat_response.file.size = fileinfo.size;
    }

    rpc_send_and_release(session, response);
    free(response);
}

static void rpc_system_storage_list_root(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    const char* hard_coded_dirs[] = {"any", "int", "ext"};

    PB_Main response = {
        .has_next = false,
        .command_id = request->command_id,
        .command_status = PB_CommandStatus_OK,
        .which_content = PB_Main_storage_list_response_tag,
    };
    furi_assert(COUNT_OF(hard_coded_dirs) < COUNT_OF(response.content.storage_list_response.file));

    for(uint32_t i = 0; i < COUNT_OF(hard_coded_dirs); ++i) {
        ++response.content.storage_list_response.file_count;
        response.content.storage_list_response.file[i].data = NULL;
        response.content.storage_list_response.file[i].size = 0;
        response.content.storage_list_response.file[i].type = PB_Storage_File_FileType_DIR;
        response.content.storage_list_response.file[i].name = strdup(hard_coded_dirs[i]);
    }

    rpc_send_and_release(session, &response);
}

static bool rpc_system_storage_list_filter(
    const PB_Storage_ListRequest* request,
    const FileInfo* fileinfo,
    const char* name) {
    bool result = false;

    do {
        if(!path_contains_only_ascii(name)) break;
        if(request->filter_max_size) {
            if(fileinfo->size > request->filter_max_size) break;
        }
        result = true;
    } while(false);

    return result;
}

static void rpc_system_storage_list_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);
    furi_assert(request->which_content == PB_Main_storage_list_request_tag);

    FURI_LOG_D(TAG, "List");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    const PB_Storage_ListRequest* list_request = &request->content.storage_list_request;

    rpc_system_storage_reset_state(rpc_storage, session, true);

    // A list request with no path has a NULL one, and strcmp() below would fault on it.
    if(!list_request->path) {
        rpc_send_and_release_empty(
            session, request->command_id, PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        return;
    }

    if(!strcmp(list_request->path, "/")) {
        rpc_system_storage_list_root(request, context);
        return;
    }

    File* dir = storage_file_alloc(rpc_storage->api);

    PB_Main response = {
        .command_id = request->command_id,
        .has_next = false,
        .which_content = PB_Main_storage_list_response_tag,
        .command_status = PB_CommandStatus_OK,
    };
    PB_Storage_ListResponse* list = &response.content.storage_list_response;

    bool include_md5 = list_request->include_md5;
    FuriString* md5 = furi_string_alloc();
    FuriString* md5_path = furi_string_alloc();
    File* file = storage_file_alloc(rpc_storage->api);

    bool finish = false;
    int i = 0;

    if(!storage_dir_open(dir, list_request->path)) {
        response.command_status = rpc_system_storage_get_file_error(dir);
        response.which_content = PB_Main_empty_tag;
        finish = true;
    }

    while(!finish) { //-V1044
        FileInfo fileinfo;
        char* name = malloc(MAX_NAME_LENGTH);
        if(storage_dir_read(dir, &fileinfo, name, MAX_NAME_LENGTH)) {
            if(rpc_system_storage_list_filter(list_request, &fileinfo, name)) {
                if(i == COUNT_OF(list->file)) {
                    list->file_count = i;
                    response.has_next = true;
                    rpc_send_and_release(session, &response);
                    i = 0;
                }
                list->file[i].type = file_info_is_dir(&fileinfo) ? PB_Storage_File_FileType_DIR :
                                                                   PB_Storage_File_FileType_FILE;
                list->file[i].size = fileinfo.size;
                list->file[i].data = NULL;
                list->file[i].name = name;

                if(include_md5 && !file_info_is_dir(&fileinfo)) {
                    furi_string_printf(md5_path, "%s/%s", list_request->path, name); //-V576

                    if(md5_string_calc_file(file, furi_string_get_cstr(md5_path), md5, NULL)) {
                        char* md5sum = list->file[i].md5sum;
                        size_t md5sum_size = sizeof(list->file[i].md5sum);
                        snprintf(md5sum, md5sum_size, "%s", furi_string_get_cstr(md5));
                    }
                }

                ++i;
            } else {
                free(name);
            }
        } else {
            list->file_count = i;
            finish = true;
            free(name);
        }
    }

    response.has_next = false;
    rpc_send_and_release(session, &response);

    furi_string_free(md5);
    furi_string_free(md5_path);
    storage_dir_close(dir);
    storage_file_free(dir);
    storage_file_free(file);
}

static void rpc_system_storage_read_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);
    furi_assert(request->which_content == PB_Main_storage_read_request_tag);

    FURI_LOG_D(TAG, "Read");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    if(!request->content.storage_read_request.path) {
        rpc_send_and_release_empty(
            session, request->command_id, PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        return;
    }

    /* use same message memory to send response */
    PB_Main* response = malloc(sizeof(PB_Main));
    memset(response, 0, sizeof(PB_Main));
    const char* path = request->content.storage_read_request.path;
    File* file = storage_file_alloc(rpc_storage->api);
    bool fs_operation_success = storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING);

    if(fs_operation_success) {
        size_t size_left = storage_file_size(file);

        response->command_id = request->command_id;
        response->which_content = PB_Main_storage_read_response_tag;
        response->command_status = PB_CommandStatus_OK;
        response->content.storage_read_response.has_file = true;

        if(size_left == 0) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
            response->content.storage_read_response.file.data =
                malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(0));
            response->content.storage_read_response.file.data->size = 0;
#pragma GCC diagnostic pop
            response->has_next = false;
            rpc_send(session, response);
        } else {
            size_t chunk_cap = MIN(size_left, MAX_DATA_SIZE);
            pb_bytes_array_t* chunk_data = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(chunk_cap));
            response->content.storage_read_response.file.data = chunk_data;

            uint8_t* staging_buf =
                (size_left > MAX_DATA_SIZE) ? rpc_system_storage_alloc_staging_buffer() : NULL;

            if(staging_buf) {
                while((size_left != 0) && fs_operation_success) {
                    size_t batch_size = MIN(size_left, STAGING_BUFFER_SIZE);
                    size_t bytes_read =
                        rpc_system_storage_file_read(file, staging_buf, batch_size);
                    if(bytes_read != batch_size) {
                        fs_operation_success = false;
                        break;
                    }

                    size_t offset = 0;
                    while(offset < bytes_read) {
                        size_t chunk_size = MIN(bytes_read - offset, MAX_DATA_SIZE);
                        memcpy(chunk_data->bytes, staging_buf + offset, chunk_size);
                        chunk_data->size = chunk_size;
                        offset += chunk_size;
                        size_left -= chunk_size;
                        response->has_next = (size_left > 0);
                        rpc_send(session, response);
                    }
                }
                free(staging_buf);
            } else {
                while((size_left != 0) && fs_operation_success) {
                    size_t read_size = MIN(size_left, MAX_DATA_SIZE);
                    size_t bytes_read =
                        rpc_system_storage_file_read(file, chunk_data->bytes, read_size);
                    if(bytes_read != read_size) {
                        fs_operation_success = false;
                        break;
                    }
                    chunk_data->size = bytes_read;
                    size_left -= bytes_read;
                    response->has_next = (size_left > 0);
                    rpc_send(session, response);
                }
            }
        }

        pb_release(&PB_Main_msg, response);
    }

    if(!fs_operation_success) {
        rpc_send_and_release_empty(
            session, request->command_id, rpc_system_storage_get_file_error(file));
    }

    free(response);
    storage_file_close(file);
    storage_file_free(file);
}

static void rpc_system_storage_write_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(context);
    furi_assert(request->which_content == PB_Main_storage_write_request_tag);

    FURI_LOG_D(TAG, "Write");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    bool fs_operation_success = true;

    if(!path_contains_only_ascii(request->content.storage_write_request.path)) {
        rpc_storage->current_command_id = request->command_id;
        rpc_send_and_release_empty(
            session, rpc_storage->current_command_id, PB_CommandStatus_ERROR_STORAGE_INVALID_NAME);
        rpc_system_storage_reset_state(rpc_storage, session, false);
        return;
    }

    if((request->command_id != rpc_storage->current_command_id) &&
       (rpc_storage->state == RpcStorageStateWriting)) {
        rpc_system_storage_reset_state(rpc_storage, session, true);
    }

    if(rpc_storage->state != RpcStorageStateWriting) {
        rpc_storage->file = storage_file_alloc(rpc_storage->api);
        rpc_storage->current_command_id = request->command_id;
        rpc_storage->state = RpcStorageStateWriting;
        rpc_storage->write_buffer = NULL;
        rpc_storage->write_buffer_used = 0;
        const char* path = request->content.storage_write_request.path;
        fs_operation_success =
            storage_file_open(rpc_storage->file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS);
        if(fs_operation_success && request->has_next) {
            rpc_storage->write_buffer = rpc_system_storage_alloc_staging_buffer();
        }
    }

    File* file = rpc_storage->file;
    bool send_response = false;

    if(fs_operation_success) {
        if(request->content.storage_write_request.has_file &&
           request->content.storage_write_request.file.data &&
           request->content.storage_write_request.file.data->size) {
            uint8_t* buffer = request->content.storage_write_request.file.data->bytes;
            size_t buffer_size = request->content.storage_write_request.file.data->size;

            if(rpc_storage->write_buffer) {
                size_t offset = 0;
                while(offset < buffer_size) {
                    size_t space = STAGING_BUFFER_SIZE - rpc_storage->write_buffer_used;
                    size_t to_copy = MIN(buffer_size - offset, space);
                    memcpy(
                        rpc_storage->write_buffer + rpc_storage->write_buffer_used,
                        buffer + offset,
                        to_copy);
                    rpc_storage->write_buffer_used += to_copy;
                    offset += to_copy;

                    if(rpc_storage->write_buffer_used == STAGING_BUFFER_SIZE) {
                        if(!rpc_system_storage_write_flush(rpc_storage)) {
                            fs_operation_success = false;
                            break;
                        }
                    }
                }
            } else {
                size_t written_size = rpc_system_storage_file_write(file, buffer, buffer_size);
                fs_operation_success = (written_size == buffer_size);
            }
        }

        if(fs_operation_success && !request->has_next) {
            fs_operation_success = rpc_system_storage_write_flush(rpc_storage);
        }

        send_response = !request->has_next;
    }

    PB_CommandStatus command_status = PB_CommandStatus_OK;
    if(!fs_operation_success) {
        send_response = true;
        command_status = rpc_system_storage_get_file_error(file);
        if(command_status == PB_CommandStatus_OK) {
            // Report errors not handled by underlying APIs
            command_status = PB_CommandStatus_ERROR_STORAGE_INTERNAL;
        }
    }

    if(send_response) {
        rpc_send_and_release_empty(session, rpc_storage->current_command_id, command_status);
        rpc_system_storage_reset_state(rpc_storage, session, false);
    }
}

static bool rpc_system_storage_is_dir_is_empty(Storage* storage, const char* path) {
    furi_assert(storage);
    furi_assert(path);

    FileInfo fileinfo;
    bool is_dir_is_empty = true;
    FS_Error error = storage_common_stat(storage, path, &fileinfo);
    if((error == FSE_OK) && file_info_is_dir(&fileinfo)) {
        File* dir = storage_file_alloc(storage);
        if(storage_dir_open(dir, path)) {
            char* name = malloc(MAX_NAME_LENGTH);
            while(storage_dir_read(dir, &fileinfo, name, MAX_NAME_LENGTH)) {
                if(path_contains_only_ascii(name)) {
                    is_dir_is_empty = false;
                    break;
                }
            }
            free(name);
        }
        storage_dir_close(dir);
        storage_file_free(dir);
    }

    return is_dir_is_empty;
}

static void rpc_system_storage_delete_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_delete_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "Delete");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    PB_CommandStatus status = PB_CommandStatus_ERROR;
    rpc_system_storage_reset_state(rpc_storage, session, true);

    char* path = request->content.storage_delete_request.path;
    if(!path) {
        status = PB_CommandStatus_ERROR_INVALID_PARAMETERS;
    } else {
        FS_Error error_remove = storage_common_remove(rpc_storage->api, path);
        // FSE_DENIED is for empty directory, but not only for this
        // that's why we have to check it
        if((error_remove == FSE_DENIED) &&
           !rpc_system_storage_is_dir_is_empty(rpc_storage->api, path)) {
            if(request->content.storage_delete_request.recursive) {
                bool deleted = storage_simply_remove_recursive(rpc_storage->api, path);
                status = deleted ? PB_CommandStatus_OK : PB_CommandStatus_ERROR;
            } else {
                status = PB_CommandStatus_ERROR_STORAGE_DIR_NOT_EMPTY;
            }
        } else if(error_remove == FSE_NOT_EXIST) {
            status = PB_CommandStatus_OK;
        } else {
            status = rpc_system_storage_get_error(error_remove);
        }
    }

    rpc_send_and_release_empty(session, request->command_id, status);
}

static void rpc_system_storage_mkdir_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_mkdir_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "Mkdir");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    PB_CommandStatus status;
    rpc_system_storage_reset_state(rpc_storage, session, true);

    char* path = request->content.storage_mkdir_request.path;
    if(path) {
        if(path_contains_only_ascii(path)) {
            FS_Error error = storage_common_mkdir(rpc_storage->api, path);
            status = rpc_system_storage_get_error(error);
        } else {
            status = PB_CommandStatus_ERROR_STORAGE_INVALID_NAME;
        }
    } else {
        status = PB_CommandStatus_ERROR_INVALID_PARAMETERS;
    }
    rpc_send_and_release_empty(session, request->command_id, status);
}

static void rpc_system_storage_md5sum_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_md5sum_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "Md5sum");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    const char* filename = request->content.storage_md5sum_request.path;
    if(!filename) {
        rpc_send_and_release_empty(
            session, request->command_id, PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        return;
    }

    File* file = storage_file_alloc(rpc_storage->api);
    FuriString* md5 = furi_string_alloc();
    FS_Error file_error;

    if(md5_string_calc_file(file, filename, md5, &file_error)) {
        PB_Main response = {
            .command_id = request->command_id,
            .command_status = PB_CommandStatus_OK,
            .which_content = PB_Main_storage_md5sum_response_tag,
            .has_next = false,
        };

        char* md5sum = response.content.storage_md5sum_response.md5sum;
        size_t md5sum_size = sizeof(response.content.storage_md5sum_response.md5sum);
        snprintf(md5sum, md5sum_size, "%s", furi_string_get_cstr(md5));

        rpc_send_and_release(session, &response);
    } else {
        rpc_send_and_release_empty(
            session, request->command_id, rpc_system_storage_get_error(file_error));
    }

    furi_string_free(md5);
    storage_file_free(file);
}

static void rpc_system_storage_rename_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_rename_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "Rename");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    PB_CommandStatus status;
    rpc_system_storage_reset_state(rpc_storage, session, true);

    if(!request->content.storage_rename_request.old_path) {
        status = PB_CommandStatus_ERROR_INVALID_PARAMETERS;
    } else if(path_contains_only_ascii(request->content.storage_rename_request.new_path)) {
        FS_Error error = storage_common_rename(
            rpc_storage->api,
            request->content.storage_rename_request.old_path,
            request->content.storage_rename_request.new_path);
        status = rpc_system_storage_get_error(error);
    } else {
        status = PB_CommandStatus_ERROR_STORAGE_INVALID_NAME;
    }

    rpc_send_and_release_empty(session, request->command_id, status);
}

static void rpc_system_storage_backup_create_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_backup_create_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "BackupCreate");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    bool backup_ok =
        request->content.storage_backup_create_request.archive_path &&
        int_backup_create(
            rpc_storage->api, request->content.storage_backup_create_request.archive_path);

    rpc_send_and_release_empty(
        session, request->command_id, backup_ok ? PB_CommandStatus_OK : PB_CommandStatus_ERROR);
}

static void rpc_system_storage_backup_restore_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_backup_restore_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "BackupRestore");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, true);

    bool backup_ok =
        request->content.storage_backup_restore_request.archive_path &&
        int_backup_unpack(
            rpc_storage->api, request->content.storage_backup_restore_request.archive_path);

    rpc_send_and_release_empty(
        session, request->command_id, backup_ok ? PB_CommandStatus_OK : PB_CommandStatus_ERROR);
}

static void rpc_system_storage_tar_extract_process(const PB_Main* request, void* context) {
    furi_assert(request);
    furi_assert(request->which_content == PB_Main_storage_tar_extract_request_tag);
    furi_assert(context);

    FURI_LOG_D(TAG, "TarExtract");

    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    PB_CommandStatus status;
    rpc_system_storage_reset_state(rpc_storage, session, true);

    TarArchive* archive = tar_archive_alloc(rpc_storage->api);

    do {
        const char *tar_path = request->content.storage_tar_extract_request.tar_path,
                   *out_path = request->content.storage_tar_extract_request.out_path;
        if(!tar_path) {
            status = PB_CommandStatus_ERROR_INVALID_PARAMETERS;
            break;
        }

        if(!path_contains_only_ascii(out_path)) {
            status = PB_CommandStatus_ERROR_STORAGE_INVALID_NAME;
            break;
        }

        TarOpenMode tar_mode = tar_archive_get_mode_for_path(tar_path);

        if(!tar_archive_open(archive, tar_path, tar_mode)) {
            status = PB_CommandStatus_ERROR_STORAGE_INVALID_PARAMETER;
            break;
        }

        if(!tar_archive_unpack_to(archive, out_path, NULL)) {
            status = PB_CommandStatus_ERROR_STORAGE_INTERNAL;
            break;
        }

        status = PB_CommandStatus_OK;
    } while(0);

    tar_archive_free(archive);
    rpc_send_and_release_empty(session, request->command_id, status);
}

void* rpc_system_storage_alloc(RpcSession* session) {
    furi_assert(session);

    RpcStorageSystem* rpc_storage = malloc(sizeof(RpcStorageSystem));
    rpc_storage->api = furi_record_open(RECORD_STORAGE);
    rpc_storage->session = session;
    rpc_storage->file = NULL;
    rpc_storage->write_buffer = NULL;
    rpc_storage->write_buffer_used = 0;
    rpc_storage->state = RpcStorageStateIdle;
    rpc_storage->current_command_id = 0;

    RpcHandler rpc_handler = {
        .message_handler = NULL,
        .decode_submessage = NULL,
        .context = rpc_storage,
    };

    rpc_handler.message_handler = rpc_system_storage_info_process;
    rpc_add_handler(session, PB_Main_storage_info_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_timestamp_process;
    rpc_add_handler(session, PB_Main_storage_timestamp_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_stat_process;
    rpc_add_handler(session, PB_Main_storage_stat_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_list_process;
    rpc_add_handler(session, PB_Main_storage_list_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_read_process;
    rpc_add_handler(session, PB_Main_storage_read_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_write_process;
    rpc_add_handler(session, PB_Main_storage_write_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_delete_process;
    rpc_add_handler(session, PB_Main_storage_delete_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_mkdir_process;
    rpc_add_handler(session, PB_Main_storage_mkdir_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_md5sum_process;
    rpc_add_handler(session, PB_Main_storage_md5sum_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_rename_process;
    rpc_add_handler(session, PB_Main_storage_rename_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_backup_create_process;
    rpc_add_handler(session, PB_Main_storage_backup_create_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_backup_restore_process;
    rpc_add_handler(session, PB_Main_storage_backup_restore_request_tag, &rpc_handler);

    rpc_handler.message_handler = rpc_system_storage_tar_extract_process;
    rpc_add_handler(session, PB_Main_storage_tar_extract_request_tag, &rpc_handler);

    return rpc_storage;
}

void rpc_system_storage_free(void* context) {
    furi_assert(context);
    RpcStorageSystem* rpc_storage = context;
    RpcSession* session = rpc_storage->session;
    furi_assert(session);

    rpc_system_storage_reset_state(rpc_storage, session, false);

    furi_record_close(RECORD_STORAGE);
    rpc_storage->api = NULL;
    free(rpc_storage);
}

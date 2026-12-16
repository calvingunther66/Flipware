#include <furi.h>
#include <furi_hal.h>
#include <power/power_service/power.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include <update_util/update_operation.h>
#include <update_util/update_manifest.h>
#include <lib/toolbox/path.h>
#include <lib/toolbox/crc32_calc.h>
#include <rpc_i.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HANDLERS  32
#define MAX_RESPONSES 16

/* ---- Mock RPC session & response capture ---- */

typedef struct {
    pb_size_t tag;
    RpcHandler handler;
} HandlerEntry;

typedef struct {
    uint32_t command_id;
    PB_CommandStatus command_status;
    pb_size_t which_content;
    bool has_next;
    PB_System_UpdateResponse_UpdateResultCode update_code;
} RecordedResponse;

struct RpcSession {
    HandlerEntry handlers[MAX_HANDLERS];
    size_t handler_count;
    RecordedResponse responses[MAX_RESPONSES];
    size_t response_count;
};

static void session_reset_responses(RpcSession* session) {
    session->response_count = 0;
}

static const RpcHandler* session_find_handler(const RpcSession* session, pb_size_t tag) {
    for(size_t i = 0; i < session->handler_count; i++) {
        if(session->handlers[i].tag == tag) {
            return &session->handlers[i].handler;
        }
    }
    return NULL;
}

void rpc_add_handler(RpcSession* session, pb_size_t message_tag, RpcHandler* handler) {
    assert(session);
    assert(handler);
    assert(session->handler_count < MAX_HANDLERS);
    session->handlers[session->handler_count].tag = message_tag;
    session->handlers[session->handler_count].handler = *handler;
    session->handler_count++;
}

void rpc_send_and_release(RpcSession* session, PB_Main* main_message) {
    assert(session);
    assert(main_message);
    assert(session->response_count < MAX_RESPONSES);

    RecordedResponse* rec = &session->responses[session->response_count++];
    memset(rec, 0, sizeof(*rec));
    rec->command_id = main_message->command_id;
    rec->command_status = main_message->command_status;
    rec->which_content = main_message->which_content;
    rec->has_next = main_message->has_next;

    if(main_message->which_content == PB_Main_system_update_response_tag) {
        rec->update_code = main_message->content.system_update_response.code;
    } else if(
        main_message->which_content == PB_Main_property_get_response_tag ||
        main_message->which_content == PB_Main_system_device_info_response_tag ||
        main_message->which_content == PB_Main_system_power_info_response_tag) {
        free(main_message->content.system_device_info_response.key);
        free(main_message->content.system_device_info_response.value);
        main_message->content.system_device_info_response.key = NULL;
        main_message->content.system_device_info_response.value = NULL;
    } else if(main_message->which_content == PB_Main_system_ping_response_tag) {
        free(main_message->content.system_ping_response.data);
        main_message->content.system_ping_response.data = NULL;
    }
}

void rpc_send_and_release_empty(RpcSession* session, uint32_t command_id, PB_CommandStatus status) {
    PB_Main response = PB_Main_init_default;
    response.command_id = command_id;
    response.command_status = status;
    response.which_content = PB_Main_empty_tag;
    rpc_send_and_release(session, &response);
}

/* ---- Mock Storage / HAL / Update Manifest ---- */

struct Storage {
    int dummy;
};

struct File {
    int dummy;
};

static Storage g_storage;
static size_t g_record_open_count = 0;
static size_t g_stat_calls = 0;
static size_t g_hal_info_calls = 0;

void* furi_record_open(const char* name) {
    assert(name);
    g_record_open_count++;
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(name);
    assert(g_record_open_count > 0);
    g_record_open_count--;
}

File* storage_file_alloc(Storage* storage) {
    (void)storage;
    return calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)file;
    (void)path;
    (void)access_mode;
    (void)open_mode;
    return false;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    (void)file;
    (void)buff;
    (void)bytes_to_read;
    return 0;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    (void)file;
    (void)buff;
    (void)bytes_to_write;
    return 0;
}

bool storage_dir_open(File* file, const char* path) {
    (void)file;
    (void)path;
    return false;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    (void)file;
    (void)fileinfo;
    (void)name;
    (void)name_length;
    return false;
}

FS_Error storage_common_fs_info(
    Storage* storage,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space) {
    (void)storage;
    (void)fs_path;
    if(total_space) {
        *total_space = 1024 * 1024;
    }
    if(free_space) {
        *free_space = 512 * 1024;
    }
    return FSE_OK;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    (void)storage;
    (void)fileinfo;
    g_stat_calls++;
    /* Mirror real storage_processing.c: allocating a FuriString from path aborts on NULL. */
    FuriString* tmp = furi_string_alloc_set_str(path);
    furi_string_free(tmp);
    return FSE_NOT_EXIST;
}

bool storage_simply_remove(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    return true;
}

UpdateManifest* update_manifest_alloc(void) {
    return calloc(1, sizeof(UpdateManifest));
}

void update_manifest_free(UpdateManifest* update_manifest) {
    free(update_manifest);
}

bool update_manifest_init(UpdateManifest* update_manifest, const char* manifest_filename) {
    (void)update_manifest;
    (void)manifest_filename;
    return false;
}

void path_append(FuriString* path, const char* suffix) {
    (void)path;
    (void)suffix;
}

void path_concat(const char* path_a, const char* path_b, FuriString* out_path) {
    (void)path_a;
    (void)path_b;
    (void)out_path;
}

void path_extract_dirname(const char* path, FuriString* dirname) {
    (void)path;
    (void)dirname;
}

uint32_t crc32_calc_file(File* file, Crc32CalcProgressCallback cb, void* context) {
    (void)file;
    (void)cb;
    (void)context;
    return 0;
}

const NotificationSequence sequence_audiovisual_alert = {0};

void notification_message(NotificationApp* app, const NotificationSequence* sequence) {
    (void)app;
    (void)sequence;
}

void power_reboot(Power* power, PowerBootMode mode) {
    (void)power;
    (void)mode;
}

void furi_hal_rtc_get_datetime(DateTime* datetime) {
    memset(datetime, 0, sizeof(*datetime));
}

void furi_hal_rtc_set_datetime(DateTime* datetime) {
    (void)datetime;
}

void furi_hal_rtc_reset_registers(void) {
}

void furi_hal_rtc_set_flag(FuriHalRtcFlag flag) {
    (void)flag;
}

void furi_hal_rtc_set_boot_mode(FuriHalRtcBootMode mode) {
    (void)mode;
}

FuriHalRtcBootMode furi_hal_rtc_get_boot_mode(void) {
    return FuriHalRtcBootModeNormal;
}

uint32_t furi_hal_rtc_get_register(FuriHalRtcRegister reg) {
    (void)reg;
    return 0;
}

void furi_hal_rtc_set_register(FuriHalRtcRegister reg, uint32_t value) {
    (void)reg;
    (void)value;
}

uint8_t furi_hal_version_get_hw_target(void) {
    return 7;
}

void furi_hal_info_get(FuriHalInfoValueCallback out, char sep, void* context) {
    (void)sep;
    g_hal_info_calls++;
    out("model", "FlipperZero", true, context);
}

void furi_hal_power_info_get(FuriHalInfoValueCallback out, char sep, void* context) {
    (void)sep;
    out("charge", "100", true, context);
}

void furi_hal_power_debug_get(FuriHalInfoValueCallback out, void* context) {
    out("debug", "0", true, context);
}

/* ---- Tests ---- */

static void test_property_get_null_and_empty(RpcSession* session) {
    const RpcHandler* prop_handler =
        session_find_handler(session, PB_Main_property_get_request_tag);
    assert(prop_handler);
    assert(prop_handler->message_handler);

    /* Omitted FT_POINTER key (NULL) must return ERROR_INVALID_PARAMETERS without crashing. */
    session_reset_responses(session);
    g_hal_info_calls = 0;
    PB_Main prop_req = {
        .command_id = 1,
        .which_content = PB_Main_property_get_request_tag,
        .content.property_get_request.key = NULL,
    };
    prop_handler->message_handler(&prop_req, prop_handler->context);

    assert(session->response_count == 1);
    assert(session->responses[0].command_id == 1);
    assert(session->responses[0].command_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(session->responses[0].which_content == PB_Main_empty_tag);
    assert(g_hal_info_calls == 0);

    /* Empty non-NULL string preserves existing validation path. */
    session_reset_responses(session);
    prop_req.command_id = 11;
    prop_req.content.property_get_request.key = "";
    prop_handler->message_handler(&prop_req, prop_handler->context);

    assert(session->response_count == 1);
    assert(session->responses[0].command_id == 11);
    assert(session->responses[0].command_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(session->responses[0].which_content == PB_Main_empty_tag);
    assert(g_hal_info_calls == 0);

    /* Valid non-NULL key keeps existing behavior. */
    session_reset_responses(session);
    prop_req.command_id = 12;
    prop_req.content.property_get_request.key = "devinfo.model";
    prop_handler->message_handler(&prop_req, prop_handler->context);

    assert(g_hal_info_calls == 1);
    assert(session->response_count == 2);
    assert(session->responses[0].command_id == 12);
    assert(session->responses[0].command_status == PB_CommandStatus_OK);
    assert(session->responses[0].which_content == PB_Main_property_get_response_tag);
    assert(session->responses[1].command_id == 12);
    assert(session->responses[1].command_status == PB_CommandStatus_OK);
    assert(session->responses[1].which_content == PB_Main_empty_tag);

    printf("PASS test_property_get_null_and_empty\n");
}

static void test_system_update_null_and_empty(RpcSession* session) {
    const RpcHandler* upd_handler =
        session_find_handler(session, PB_Main_system_update_request_tag);
    assert(upd_handler);
    assert(upd_handler->message_handler);

    /* Omitted FT_POINTER update_manifest (NULL) must return ERROR_INVALID_PARAMETERS early. */
    session_reset_responses(session);
    g_stat_calls = 0;
    PB_Main upd_req = {
        .command_id = 2,
        .which_content = PB_Main_system_update_request_tag,
        .content.system_update_request.update_manifest = NULL,
    };
    upd_handler->message_handler(&upd_req, upd_handler->context);

    assert(session->response_count == 1);
    assert(session->responses[0].command_id == 2);
    assert(session->responses[0].command_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(g_stat_calls == 0);
    assert(g_record_open_count == 0);

    /* Empty non-NULL string follows update_operation_prepare -> ManifestFolderNotFound. */
    session_reset_responses(session);
    g_stat_calls = 0;
    upd_req.command_id = 22;
    upd_req.content.system_update_request.update_manifest = "";
    upd_handler->message_handler(&upd_req, upd_handler->context);

    assert(g_stat_calls == 1);
    assert(g_record_open_count == 0);
    assert(session->response_count == 1);
    assert(session->responses[0].command_id == 22);
    assert(session->responses[0].command_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(session->responses[0].which_content == PB_Main_system_update_response_tag);
    assert(
        session->responses[0].update_code ==
        (PB_System_UpdateResponse_UpdateResultCode)UpdatePrepareResultManifestFolderNotFound);

    printf("PASS test_system_update_null_and_empty\n");
}

static void test_update_operation_prepare_null(void) {
    g_stat_calls = 0;
    UpdatePrepareResult res = update_operation_prepare(NULL);
    assert(res == UpdatePrepareResultManifestPathInvalid);
    assert(g_stat_calls == 0);
    assert(g_record_open_count == 0);

    /* Empty non-NULL string still checks storage_common_stat. */
    res = update_operation_prepare("");
    assert(res == UpdatePrepareResultManifestFolderNotFound);
    assert(g_stat_calls == 1);
    assert(g_record_open_count == 0);

    printf("PASS test_update_operation_prepare_null\n");
}

int main(void) {
    RpcSession session = {0};
    rpc_system_property_alloc(&session);
    rpc_system_system_alloc(&session);

    test_property_get_null_and_empty(&session);
    test_system_update_null_and_empty(&session);
    test_update_operation_prepare_null();

    return 0;
}

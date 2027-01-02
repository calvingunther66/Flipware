#include <assert.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <furi.h>
#include <core/event_flag.h>
#include <core/record.h>
#include <ibutton/ibutton_key.h>
#include <ibutton/ibutton_key_i.h>
#include <ibutton/ibutton_protocols.h>
#include <ibutton/ibutton_settings.h>
#include <ibutton/ibutton_worker.h>
#include <ibutton/ibutton_worker_i.h>
#include <one_wire/maxim_crc.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <toolbox/pipe.h>

#include "ibutton/ibutton_i.h"

/* External declarations for functions under test */
void ibutton_cli_write(PipeSide* pipe, FuriString* args);

/* =========================================================================
 * Stub globals and recorders
 * ========================================================================= */

struct Icon {
    int dummy;
};
const Icon I_iButtonKey_49x44 = {.dummy = 0};

struct NotificationSequence {
    int id;
};
const NotificationSequence sequence_error = {.id = 1};

struct NotificationApp {
    int dummy;
};
static struct NotificationApp g_notification_app;
static int g_notification_open_count = 0;
static int g_notification_close_count = 0;
static int g_sequence_error_count = 0;

struct FuriMessageQueue {
    uint32_t msg_size;
    int put_count;
    int last_msg_type;
};

struct FuriThread {
    void* context;
};

struct FuriEventFlag {
    uint32_t flags;
};

struct iButtonProtocols {
    int dummy;
};

static int g_queue_put_count = 0;
static int g_queue_last_msg_type = -1;
static bool g_auto_complete_valid_cli_write = false;
static iButtonWorker* g_last_worker = NULL;

static char g_widget_header[128];
static char g_widget_text_box[256];
static int g_widget_reset_count = 0;

#define MAX_EVENTS 32
static uint32_t g_notifications[MAX_EVENTS];
static size_t g_notification_count = 0;

static uint32_t g_custom_events[MAX_EVENTS];
static size_t g_custom_event_count = 0;

static iButtonWriteTargetMask g_settings_mask = IBUTTON_WRITE_TARGET_MASK_ALL;

static void reset_recorders(void) {
    g_queue_put_count = 0;
    g_queue_last_msg_type = -1;
    g_auto_complete_valid_cli_write = false;
    g_widget_header[0] = '\0';
    g_widget_text_box[0] = '\0';
    g_widget_reset_count = 0;
    g_notification_count = 0;
    g_custom_event_count = 0;
    g_notification_open_count = 0;
    g_notification_close_count = 0;
    g_sequence_error_count = 0;
}

/* =========================================================================
 * Furi RTOS stubs
 * ========================================================================= */

FuriMessageQueue* furi_message_queue_alloc(uint32_t msg_count, uint32_t msg_size) {
    (void)msg_count;
    FuriMessageQueue* q = malloc(sizeof(FuriMessageQueue));
    q->msg_size = msg_size;
    q->put_count = 0;
    q->last_msg_type = -1;
    return q;
}

void furi_message_queue_free(FuriMessageQueue* instance) {
    free(instance);
}

FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout) {
    (void)timeout;
    int msg_type = -1;
    memcpy(&msg_type, msg_ptr, sizeof(int));
    instance->put_count++;
    instance->last_msg_type = msg_type;
    g_queue_put_count++;
    g_queue_last_msg_type = msg_type;

    /* In CLI valid-write test, simulate worker thread reporting WriteOK when WriteId is queued */
    if(g_auto_complete_valid_cli_write && msg_type == 3 && g_last_worker &&
       g_last_worker->write_cb) {
        g_last_worker->write_cb(g_last_worker->cb_ctx, iButtonWorkerWriteOK);
    }
    return FuriStatusOk;
}

FuriStatus furi_message_queue_get(FuriMessageQueue* instance, void* msg_ptr, uint32_t timeout) {
    (void)instance;
    (void)msg_ptr;
    (void)timeout;
    return FuriStatusErrorTimeout;
}

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    (void)name;
    (void)stack_size;
    (void)callback;
    FuriThread* t = malloc(sizeof(FuriThread));
    t->context = context;
    g_last_worker = (iButtonWorker*)context;
    return t;
}

void furi_thread_free(FuriThread* thread) {
    free(thread);
}

void furi_thread_start(FuriThread* thread) {
    (void)thread;
}

void furi_thread_join(FuriThread* thread) {
    (void)thread;
}

FuriEventFlag* furi_event_flag_alloc(void) {
    FuriEventFlag* ef = malloc(sizeof(FuriEventFlag));
    ef->flags = 0;
    return ef;
}

void furi_event_flag_free(FuriEventFlag* instance) {
    free(instance);
}

uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags) {
    instance->flags |= flags;
    return instance->flags;
}

uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout) {
    (void)options;
    (void)timeout;
    uint32_t matched = instance->flags & flags;
    instance->flags &= ~matched;
    return matched;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_NOTIFICATION) == 0);
    g_notification_open_count++;
    return &g_notification_app;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_NOTIFICATION) == 0);
    g_notification_close_count++;
}

void notification_message(NotificationApp* instance, const NotificationSequence* sequence) {
    assert(instance == &g_notification_app);
    if(sequence == &sequence_error) {
        g_sequence_error_count++;
    }
}

/* =========================================================================
 * Worker mode table & write target stubs
 * ========================================================================= */

static void dummy_mode_fn(iButtonWorker* worker) {
    (void)worker;
}

const iButtonWorkerModeType ibutton_worker_modes[] = {
    {.quant = FuriWaitForever,
     .start = dummy_mode_fn,
     .tick = dummy_mode_fn,
     .stop = dummy_mode_fn},
    {.quant = 100, .start = dummy_mode_fn, .tick = dummy_mode_fn, .stop = dummy_mode_fn},
    {.quant = 1000, .start = dummy_mode_fn, .tick = dummy_mode_fn, .stop = dummy_mode_fn},
    {.quant = 1000, .start = dummy_mode_fn, .tick = dummy_mode_fn, .stop = dummy_mode_fn},
    {.quant = 1000, .start = dummy_mode_fn, .tick = dummy_mode_fn, .stop = dummy_mode_fn},
    {.quant = 100, .start = dummy_mode_fn, .tick = dummy_mode_fn, .stop = dummy_mode_fn},
};

iButtonWriteTargetMask ibutton_write_targets_default(void) {
    return IBUTTON_WRITE_TARGET_MASK_ALL;
}

const char* ibutton_write_target_name(iButtonWriteTarget target) {
    (void)target;
    return "RW1990.1";
}

iButtonWriteTargetMask ibutton_settings_get_write_targets(void) {
    return g_settings_mask;
}

/* =========================================================================
 * GUI / Scene / App stubs
 * ========================================================================= */

void widget_reset(Widget* widget) {
    (void)widget;
    g_widget_reset_count++;
    g_widget_header[0] = '\0';
    g_widget_text_box[0] = '\0';
}

void widget_add_icon_element(Widget* widget, uint8_t x, uint8_t y, const Icon* icon) {
    (void)widget;
    (void)x;
    (void)y;
    (void)icon;
}

void widget_add_string_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    Font font,
    const char* text) {
    (void)widget;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    (void)font;
    snprintf(g_widget_header, sizeof(g_widget_header), "%s", text);
}

void widget_add_string_multiline_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    Font font,
    const char* text) {
    (void)widget;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    (void)font;
    snprintf(g_widget_header, sizeof(g_widget_header), "%s", text);
}

void widget_add_text_box_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    Align horizontal,
    Align vertical,
    const char* text,
    bool strip_to_dots) {
    (void)widget;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)horizontal;
    (void)vertical;
    (void)strip_to_dots;
    snprintf(g_widget_text_box, sizeof(g_widget_text_box), "%s", text);
}

void scene_manager_next_scene(SceneManager* scene_manager, uint32_t next_scene_id) {
    (void)scene_manager;
    (void)next_scene_id;
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    (void)view_dispatcher;
    if(g_custom_event_count < MAX_EVENTS) {
        g_custom_events[g_custom_event_count++] = event;
    }
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    (void)view_dispatcher;
    (void)view_id;
}

void ibutton_notification_message(iButton* ibutton, uint32_t message) {
    (void)ibutton;
    if(g_notification_count < MAX_EVENTS) {
        g_notifications[g_notification_count++] = message;
    }
}

/* =========================================================================
 * CLI args & pipe stubs
 * ========================================================================= */

bool cli_is_pipe_broken_or_is_etx_next_char(PipeSide* pipe) {
    (void)pipe;
    return true;
}

bool args_read_string_and_trim(FuriString* args, FuriString* word) {
    furi_string_trim(args);
    if(furi_string_empty(args)) return false;
    size_t sp = furi_string_search_char(args, ' ');
    if(sp == FURI_STRING_FAILURE) {
        furi_string_set(word, args);
        furi_string_reset(args);
    } else {
        furi_string_set_n(word, args, 0, sp);
        furi_string_right(args, sp + 1);
        furi_string_trim(args);
    }
    return true;
}

static int hex_nibble(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool args_read_hex_bytes(FuriString* args, uint8_t* bytes, size_t bytes_count) {
    furi_string_trim(args);
    const char* s = furi_string_get_cstr(args);
    if(strlen(s) < bytes_count * 2) return false;
    for(size_t i = 0; i < bytes_count; i++) {
        int hi = hex_nibble(s[i * 2]);
        int lo = hex_nibble(s[i * 2 + 1]);
        if(hi < 0 || lo < 0) return false;
        bytes[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* =========================================================================
 * Fake iButtonProtocols using real maxim_crc8 + Dallas CRC markup format
 * ========================================================================= */

enum {
    ProtoDallas = 0, /* WriteId | WriteCopy, Dallas 8-byte CRC */
    ProtoDallasIdOnly = 1, /* WriteId only, Dallas 8-byte CRC */
    ProtoMiscNoWrite = 2, /* No write features, empty render_error */
    ProtoEmptyError = 3, /* WriteId, always invalid, empty render_error */
};

iButtonProtocols* ibutton_protocols_alloc(void) {
    return malloc(sizeof(iButtonProtocols));
}

void ibutton_protocols_free(iButtonProtocols* protocols) {
    free(protocols);
}

size_t ibutton_protocols_get_max_data_size(iButtonProtocols* protocols) {
    (void)protocols;
    return 8;
}

iButtonProtocolId ibutton_protocols_get_id_by_name(iButtonProtocols* protocols, const char* name) {
    (void)protocols;
    if(strcmp(name, "Dallas") == 0) return ProtoDallas;
    if(strcmp(name, "DallasIdOnly") == 0) return ProtoDallasIdOnly;
    if(strcmp(name, "MiscNoWrite") == 0) return ProtoMiscNoWrite;
    if(strcmp(name, "EmptyError") == 0) return ProtoEmptyError;
    return iButtonProtocolIdInvalid;
}

const char* ibutton_protocols_get_name(iButtonProtocols* protocols, iButtonProtocolId id) {
    (void)protocols;
    switch(id) {
    case ProtoDallas:
        return "DS1990";
    case ProtoDallasIdOnly:
        return "DS1990";
    case ProtoMiscNoWrite:
        return "MiscNoWrite";
    case ProtoEmptyError:
        return "EmptyError";
    default:
        return "Unknown";
    }
}

uint32_t ibutton_protocols_get_features(iButtonProtocols* protocols, iButtonProtocolId id) {
    (void)protocols;
    switch(id) {
    case ProtoDallas:
        return iButtonProtocolFeatureWriteId | iButtonProtocolFeatureWriteCopy;
    case ProtoDallasIdOnly:
        return iButtonProtocolFeatureWriteId;
    case ProtoMiscNoWrite:
        return 0;
    case ProtoEmptyError:
        return iButtonProtocolFeatureWriteId;
    default:
        return 0;
    }
}

void ibutton_protocols_get_editable_data(
    iButtonProtocols* protocols,
    const iButtonKey* key,
    iButtonEditableData* editable) {
    (void)protocols;
    editable->ptr = ibutton_key_get_protocol_data(key);
    editable->size = 8;
}

bool ibutton_protocols_is_valid(iButtonProtocols* protocols, const iButtonKey* key) {
    (void)protocols;
    const iButtonProtocolId id = ibutton_key_get_protocol_id(key);
    const uint8_t* data = ibutton_key_get_protocol_data(key);

    if(id == ProtoDallas || id == ProtoDallasIdOnly) {
        return maxim_crc8(data, 7, MAXIM_CRC8_INIT) == data[7];
    }
    if(id == ProtoMiscNoWrite) {
        return true;
    }
    if(id == ProtoEmptyError) {
        return false;
    }
    return false;
}

void ibutton_protocols_render_error(
    iButtonProtocols* protocols,
    const iButtonKey* key,
    FuriString* result) {
    (void)protocols;
    const iButtonProtocolId id = ibutton_key_get_protocol_id(key);
    const uint8_t* data = ibutton_key_get_protocol_data(key);

    if((id == ProtoDallas || id == ProtoDallasIdOnly) &&
       maxim_crc8(data, 7, MAXIM_CRC8_INIT) != data[7]) {
        /* Exact format produced by dallas_common_render_crc_error() */
        furi_string_set(result, "\e#CRC Error\e#\n");
        for(size_t i = 0; i < 8; ++i) {
            furi_string_cat_printf(result, (i < 7) ? "%02X " : "\e!%02X\e!", data[i]);
        }
        furi_string_cat_printf(
            result, "\nExpected CRC: \e!%02X\e!", maxim_crc8(data, 7, MAXIM_CRC8_INIT));
    }
    /* MiscNoWrite / EmptyError leave result empty, matching protocol_group_misc.c */
}

/* =========================================================================
 * Helper: capture stdout during CLI invocation
 * ========================================================================= */

static void capture_cli_write(const char* arg_str, char* out_buf, size_t out_size) {
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    fflush(stdout);
    int saved_stdout = dup(STDOUT_FILENO);
    assert(saved_stdout >= 0);
    assert(dup2(pipefd[1], STDOUT_FILENO) >= 0);
    close(pipefd[1]);

    FuriString* args = furi_string_alloc_set(arg_str);
    ibutton_cli_write(NULL, args);
    furi_string_free(args);

    fflush(stdout);
    assert(dup2(saved_stdout, STDOUT_FILENO) >= 0);
    close(saved_stdout);

    ssize_t n = read(pipefd[0], out_buf, out_size - 1);
    close(pipefd[0]);
    assert(n >= 0);
    out_buf[n] = '\0';
}

/* =========================================================================
 * Worker callback recorder
 * ========================================================================= */

typedef struct {
    int calls;
    iButtonWorkerWriteResult last_result;
} WriteCbRecorder;

static void record_write_cb(void* ctx, iButtonWorkerWriteResult result) {
    WriteCbRecorder* rec = ctx;
    rec->calls++;
    rec->last_result = result;
}

static void fill_dallas_key(iButtonKey* key, iButtonProtocolId id, bool valid_crc) {
    ibutton_key_set_protocol_id(key, id);
    uint8_t* data = ibutton_key_get_protocol_data(key);
    const uint8_t rom[7] = {0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    memcpy(data, rom, 7);
    uint8_t crc = maxim_crc8(rom, 7, MAXIM_CRC8_INIT);
    data[7] = valid_crc ? crc : (uint8_t)(crc ^ 0xFF);
}

/* =========================================================================
 * Test cases
 * ========================================================================= */

static void test_worker_rejects_invalid_dallas_crc(void) {
    reset_recorders();
    iButtonProtocols* protocols = ibutton_protocols_alloc();
    iButtonWorker* worker = ibutton_worker_alloc(protocols);
    iButtonKey* key = ibutton_key_alloc(8);
    WriteCbRecorder rec = {0};

    ibutton_worker_write_set_callback(worker, record_write_cb, &rec);
    fill_dallas_key(key, ProtoDallas, false);

    ibutton_worker_write_id_start(worker, key);
    assert(rec.calls == 1);
    assert(rec.last_result == iButtonWorkerWriteCannotWrite);
    assert(g_queue_put_count == 0);

    ibutton_worker_write_copy_start(worker, key);
    assert(rec.calls == 2);
    assert(rec.last_result == iButtonWorkerWriteCannotWrite);
    assert(g_queue_put_count == 0);

    ibutton_key_free(key);
    ibutton_worker_free(worker);
    ibutton_protocols_free(protocols);
}

static void test_worker_rejects_unsupported_write_features_and_invalid_id(void) {
    reset_recorders();
    iButtonProtocols* protocols = ibutton_protocols_alloc();
    iButtonWorker* worker = ibutton_worker_alloc(protocols);
    iButtonKey* key = ibutton_key_alloc(8);
    WriteCbRecorder rec = {0};

    ibutton_worker_write_set_callback(worker, record_write_cb, &rec);

    /* Protocol with no write features */
    ibutton_key_set_protocol_id(key, ProtoMiscNoWrite);
    ibutton_worker_write_id_start(worker, key);
    assert(rec.calls == 1);
    assert(rec.last_result == iButtonWorkerWriteCannotWrite);
    assert(g_queue_put_count == 0);

    ibutton_worker_write_copy_start(worker, key);
    assert(rec.calls == 2);
    assert(rec.last_result == iButtonWorkerWriteCannotWrite);
    assert(g_queue_put_count == 0);

    /* Protocol with WriteId only: WriteCopy must be rejected up front */
    fill_dallas_key(key, ProtoDallasIdOnly, true);
    ibutton_worker_write_copy_start(worker, key);
    assert(rec.calls == 3);
    assert(rec.last_result == iButtonWorkerWriteCannotWrite);
    assert(g_queue_put_count == 0);

    /* Invalid protocol id must be rejected without crashing */
    ibutton_key_set_protocol_id(key, iButtonProtocolIdInvalid);
    ibutton_worker_write_id_start(worker, key);
    assert(rec.calls == 4);
    assert(rec.last_result == iButtonWorkerWriteCannotWrite);
    assert(g_queue_put_count == 0);

    ibutton_key_free(key);
    ibutton_worker_free(worker);
    ibutton_protocols_free(protocols);
}

static void test_worker_valid_key_queues_write_unchanged(void) {
    reset_recorders();
    iButtonProtocols* protocols = ibutton_protocols_alloc();
    iButtonWorker* worker = ibutton_worker_alloc(protocols);
    iButtonKey* key = ibutton_key_alloc(8);
    WriteCbRecorder rec = {0};

    ibutton_worker_write_set_callback(worker, record_write_cb, &rec);
    fill_dallas_key(key, ProtoDallas, true);

    ibutton_worker_write_id_start(worker, key);
    assert(rec.calls == 0);
    assert(g_queue_put_count == 1);
    assert(g_queue_last_msg_type == 3); /* iButtonMessageWriteId */

    ibutton_worker_write_copy_start(worker, key);
    assert(rec.calls == 0);
    assert(g_queue_put_count == 2);
    assert(g_queue_last_msg_type == 4); /* iButtonMessageWriteCopy */

    ibutton_key_free(key);
    ibutton_worker_free(worker);
    ibutton_protocols_free(protocols);
}

static void test_scene_write_shows_crc_error_and_clears_red_led_on_exit(void) {
    reset_recorders();
    iButton ibutton = {0};
    ibutton.protocols = ibutton_protocols_alloc();
    ibutton.worker = ibutton_worker_alloc(ibutton.protocols);
    ibutton.key = ibutton_key_alloc(8);
    ibutton.file_path = furi_string_alloc();
    ibutton.write_mode = iButtonWriteModeId;

    fill_dallas_key(ibutton.key, ProtoDallas, false);

    /* Entering scene triggers worker rejection -> custom event queued */
    ibutton_scene_write_on_enter(&ibutton);
    assert(g_queue_put_count == 0);
    assert(g_custom_event_count == 1);
    assert(g_custom_events[0] == iButtonCustomEventWorkerWriteCannotWrite);

    /* Dispatch the custom event to the scene */
    g_notification_count = 0;
    SceneManagerEvent ev = {
        .type = SceneManagerEventTypeCustom,
        .event = iButtonCustomEventWorkerWriteCannotWrite,
    };
    assert(ibutton_scene_write_on_event(&ibutton, ev) == true);
    assert(strcmp(g_widget_header, "Cannot Write") == 0);
    assert(strstr(g_widget_text_box, "CRC Error") != NULL);
    assert(strstr(g_widget_text_box, "Expected CRC:") != NULL);

    /* BlinkStop -> Error -> RedOn */
    assert(g_notification_count == 3);
    assert(g_notifications[0] == iButtonNotificationMessageBlinkStop);
    assert(g_notifications[1] == iButtonNotificationMessageError);
    assert(g_notifications[2] == iButtonNotificationMessageRedOn);

    /* Exiting scene clears the red LED */
    g_notification_count = 0;
    ibutton_scene_write_on_exit(&ibutton);
    bool saw_red_off = false;
    bool saw_blink_stop = false;
    for(size_t i = 0; i < g_notification_count; i++) {
        if(g_notifications[i] == iButtonNotificationMessageRedOff) saw_red_off = true;
        if(g_notifications[i] == iButtonNotificationMessageBlinkStop) saw_blink_stop = true;
    }
    assert(saw_red_off);
    assert(saw_blink_stop);

    furi_string_free(ibutton.file_path);
    ibutton_key_free(ibutton.key);
    ibutton_worker_free(ibutton.worker);
    ibutton_protocols_free(ibutton.protocols);
}

static void test_scene_write_empty_error_fallback(void) {
    reset_recorders();
    iButton ibutton = {0};
    ibutton.protocols = ibutton_protocols_alloc();
    ibutton.worker = ibutton_worker_alloc(ibutton.protocols);
    ibutton.key = ibutton_key_alloc(8);
    ibutton.file_path = furi_string_alloc();
    ibutton.write_mode = iButtonWriteModeId;

    ibutton_key_set_protocol_id(ibutton.key, ProtoMiscNoWrite);

    SceneManagerEvent ev = {
        .type = SceneManagerEventTypeCustom,
        .event = iButtonCustomEventWorkerWriteCannotWrite,
    };
    assert(ibutton_scene_write_on_event(&ibutton, ev) == true);
    assert(strcmp(g_widget_header, "Cannot Write") == 0);
    assert(strcmp(g_widget_text_box, "This key cannot be written") == 0);
    assert(g_notification_count == 3);
    assert(g_notifications[0] == iButtonNotificationMessageBlinkStop);
    assert(g_notifications[1] == iButtonNotificationMessageError);
    assert(g_notifications[2] == iButtonNotificationMessageRedOn);

    furi_string_free(ibutton.file_path);
    ibutton_key_free(ibutton.key);
    ibutton_worker_free(ibutton.worker);
    ibutton_protocols_free(ibutton.protocols);
}

static void test_cli_write_invalid_dallas_crc_strips_markup_and_alerts(void) {
    reset_recorders();
    const uint8_t rom[7] = {0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint8_t expected_crc = maxim_crc8(rom, 7, MAXIM_CRC8_INIT);
    const uint8_t bad_crc = (uint8_t)(expected_crc ^ 0xFF);

    char args_buf[64];
    snprintf(args_buf, sizeof(args_buf), "Dallas 01112233445566%02X", bad_crc);

    char out[512];
    capture_cli_write(args_buf, out, sizeof(out));

    assert(strstr(out, "Write fail:") != NULL);
    assert(strstr(out, "CRC Error") != NULL);
    assert(strstr(out, "Expected CRC:") != NULL);
    /* Widget escape markup must be stripped before CLI printing */
    assert(strchr(out, '\e') == NULL);
    assert(g_sequence_error_count == 1);
    assert(g_notification_open_count == 1);
    assert(g_notification_close_count == 1);
}

static void test_cli_write_empty_error_fallback(void) {
    reset_recorders();
    char out[512];
    capture_cli_write("EmptyError 0102030405060708", out, sizeof(out));

    assert(strstr(out, "Write fail: This key cannot be written") != NULL);
    assert(g_sequence_error_count == 1);
    assert(g_notification_open_count == 1);
    assert(g_notification_close_count == 1);
}

static void test_cli_write_valid_key_succeeds(void) {
    reset_recorders();
    g_auto_complete_valid_cli_write = true;

    const uint8_t rom[7] = {0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint8_t expected_crc = maxim_crc8(rom, 7, MAXIM_CRC8_INIT);

    char args_buf[64];
    snprintf(args_buf, sizeof(args_buf), "Dallas 01112233445566%02X", expected_crc);

    char out[512];
    capture_cli_write(args_buf, out, sizeof(out));

    assert(strstr(out, "Write success") != NULL);
    assert(g_sequence_error_count == 0);
}

int main(void) {
    test_worker_rejects_invalid_dallas_crc();
    test_worker_rejects_unsupported_write_features_and_invalid_id();
    test_worker_valid_key_queues_write_unchanged();
    test_scene_write_shows_crc_error_and_clears_red_led_on_exit();
    test_scene_write_empty_error_fallback();
    test_cli_write_invalid_dallas_crc_strips_markup_and_alerts();
    test_cli_write_empty_error_fallback();
    test_cli_write_valid_key_succeeds();
    printf("ibutton_write_error: all tests passed\n");
    return 0;
}

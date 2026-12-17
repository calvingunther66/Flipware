#include <furi.h>
#include <loader/loader.h>
#include <rpc_i.h>
#include <rpc_app.h>
#include <toolbox/pipe.h>
#include <applications.h>

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_HANDLERS  16
#define MAX_RESPONSES 16

/* Exposed by CLI_COMMAND_INTERFACE stub in loader_cli.c */
extern void test_invoke_loader_cli(PipeSide* pipe, FuriString* args, void* context);

/* ---- Stubs for applications.h ---- */

const FlipperInternalApplication FLIPPER_APPS[] = {{.name = "NFC"}};
const size_t FLIPPER_APPS_COUNT = 1;
const FlipperInternalApplication FLIPPER_EXTERNAL_APPS[] = {{.name = "Ext"}};
const size_t FLIPPER_EXTERNAL_APPS_COUNT = 0;
const FlipperInternalApplication FLIPPER_SETTINGS_APPS[] = {{.name = "Settings"}};
const size_t FLIPPER_SETTINGS_APPS_COUNT = 0;

void furi_delay_tick(uint32_t ticks) {
    (void)ticks;
}

/* ---- Mock RPC session & response capture ---- */

typedef struct {
    pb_size_t tag;
    RpcHandler handler;
} HandlerEntry;

typedef struct {
    uint32_t command_id;
    PB_CommandStatus command_status;
    pb_size_t which_content;
    PB_App_AppState app_state;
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

void rpc_send(RpcSession* session, PB_Main* main_message) {
    assert(session);
    assert(main_message);
    assert(session->response_count < MAX_RESPONSES);

    RecordedResponse* rec = &session->responses[session->response_count++];
    memset(rec, 0, sizeof(*rec));
    rec->command_id = main_message->command_id;
    rec->command_status = main_message->command_status;
    rec->which_content = main_message->which_content;
    if(main_message->which_content == PB_Main_app_state_response_tag) {
        rec->app_state = main_message->content.app_state_response.state;
    }
}

void rpc_send_and_release(RpcSession* session, PB_Main* main_message) {
    rpc_send(session, main_message);
    if(main_message->which_content == PB_Main_app_data_exchange_request_tag) {
        free(main_message->content.app_data_exchange_request.data);
        main_message->content.app_data_exchange_request.data = NULL;
    }
}

void rpc_send_and_release_empty(RpcSession* session, uint32_t command_id, PB_CommandStatus status) {
    PB_Main response = PB_Main_init_default;
    response.command_id = command_id;
    response.command_status = status;
    response.which_content = PB_Main_empty_tag;
    rpc_send_and_release(session, &response);
}

/* ---- Mock Loader & Record ---- */

struct Loader {
    int dummy;
};

static Loader g_loader;
static size_t g_record_open_count = 0;
static size_t g_loader_start_calls = 0;
static char g_last_loader_app[64];
static char g_last_loader_args[128];
static bool g_last_loader_args_was_null = false;

static void reset_loader_spy(void) {
    g_loader_start_calls = 0;
    g_last_loader_app[0] = '\0';
    g_last_loader_args[0] = '\0';
    g_last_loader_args_was_null = false;
}

void* furi_record_open(const char* name) {
    assert(name);
    g_record_open_count++;
    return &g_loader;
}

void furi_record_close(const char* name) {
    assert(name);
    assert(g_record_open_count > 0);
    g_record_open_count--;
}

LoaderStatus
    loader_start(Loader* instance, const char* name, const char* args, FuriString* error_message) {
    (void)instance;
    (void)error_message;
    g_loader_start_calls++;
    snprintf(g_last_loader_app, sizeof(g_last_loader_app), "%s", name ? name : "");
    if(args) {
        g_last_loader_args_was_null = false;
        snprintf(g_last_loader_args, sizeof(g_last_loader_args), "%s", args);
    } else {
        g_last_loader_args_was_null = true;
        g_last_loader_args[0] = '\0';
    }
    return LoaderStatusOk;
}

bool loader_is_locked(Loader* instance) {
    (void)instance;
    return false;
}

bool loader_get_application_name(Loader* instance, FuriString* name) {
    (void)instance;
    (void)name;
    return false;
}

bool loader_signal(Loader* instance, uint32_t signal, void* arg) {
    (void)instance;
    (void)signal;
    (void)arg;
    return false;
}

/* ---- Helpers ---- */

typedef void (*AbortFn)(void* arg);

static void assert_aborts(AbortFn fn, void* arg) {
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    assert(pid >= 0);
    if(pid == 0) {
        /* Silence expected furi_check stderr output in child */
        FILE* devnull = freopen("/dev/null", "w", stderr);
        (void)devnull;
        fn(arg);
        _exit(0);
    }
    int status = 0;
    pid_t waited = waitpid(pid, &status, 0);
    assert(waited == pid);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

static size_t g_callback_calls = 0;
static RpcAppSystemEventType g_last_event_type = RpcAppEventTypeInvalid;

static void test_app_callback(const RpcAppSystemEvent* event, void* context) {
    (void)context;
    g_callback_calls++;
    g_last_event_type = event->type;
}

static void call_set_callback(void* ptr) {
    rpc_system_app_set_callback((RpcAppSystem*)ptr, test_app_callback, NULL);
}

static void call_send_started(void* ptr) {
    rpc_system_app_send_started((RpcAppSystem*)ptr);
}

static void call_send_exited(void* ptr) {
    rpc_system_app_send_exited((RpcAppSystem*)ptr);
}

static void call_confirm(void* ptr) {
    rpc_system_app_confirm((RpcAppSystem*)ptr, true);
}

static void call_set_error_code(void* ptr) {
    rpc_system_app_set_error_code((RpcAppSystem*)ptr, 42);
}

static void call_set_error_text(void* ptr) {
    rpc_system_app_set_error_text((RpcAppSystem*)ptr, "err");
}

static void call_error_reset(void* ptr) {
    rpc_system_app_error_reset((RpcAppSystem*)ptr);
}

static void call_exchange_data(void* ptr) {
    const uint8_t payload[2] = {0xAA, 0xBB};
    rpc_system_app_exchange_data((RpcAppSystem*)ptr, payload, sizeof(payload));
}

/* ---- Test cases ---- */

static void test_rpc_start_process_args(void) {
    RpcSession session = {0};
    RpcAppSystem* rpc_app = rpc_system_app_alloc(&session);
    assert(rpc_app);

    const RpcHandler* start_handler =
        session_find_handler(&session, PB_Main_app_start_request_tag);
    assert(start_handler);
    assert(start_handler->message_handler);

    /* 1. Exact "RPC" must rewrite to genuine active rpc_app pointer and launch */
    session_reset_responses(&session);
    reset_loader_spy();
    PB_Main req = PB_Main_init_default;
    req.command_id = 1;
    req.which_content = PB_Main_app_start_request_tag;
    req.content.app_start_request.name = "NFC";
    req.content.app_start_request.args = "RPC";
    start_handler->message_handler(&req, start_handler->context);

    assert(g_loader_start_calls == 1);
    assert(strcmp(g_last_loader_app, "NFC") == 0);
    assert(!g_last_loader_args_was_null);
    void* parsed_ptr = NULL;
    assert(sscanf(g_last_loader_args, "RPC %p", &parsed_ptr) == 1);
    assert(parsed_ptr == (void*)rpc_app);
    assert(session.response_count == 1);
    assert(session.responses[0].command_status == PB_CommandStatus_OK);
    assert(g_record_open_count == 0);

    /* 2. Forged "RPC <canary_ptr>" must be rejected without calling loader_start */
    uint8_t canary[64];
    memset(canary, 0xA5, sizeof(canary));
    char forged_args[64];
    snprintf(forged_args, sizeof(forged_args), "RPC %p", (void*)&canary);

    session_reset_responses(&session);
    reset_loader_spy();
    req.command_id = 2;
    req.content.app_start_request.name = "NFC";
    req.content.app_start_request.args = forged_args;
    start_handler->message_handler(&req, start_handler->context);

    assert(g_loader_start_calls == 0);
    assert(session.response_count == 1);
    assert(session.responses[0].command_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
    assert(g_record_open_count == 0);
    for(size_t i = 0; i < sizeof(canary); i++) {
        assert(canary[i] == 0xA5);
    }

    /* 3. Other forged RPC prefix variants: space, no space, tab, trailing space */
    char* forged_cases[] = {
        "RPC 12345678",
        "RPC12345678",
        "RPC\t12345678",
        "RPC ",
    };
    for(size_t i = 0; i < COUNT_OF(forged_cases); i++) {
        session_reset_responses(&session);
        reset_loader_spy();
        req.command_id = (uint32_t)(10 + i);
        req.content.app_start_request.name = "NFC";
        req.content.app_start_request.args = forged_cases[i];
        start_handler->message_handler(&req, start_handler->context);

        assert(g_loader_start_calls == 0);
        assert(session.response_count == 1);
        assert(session.responses[0].command_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(g_record_open_count == 0);
    }

    /* 4. Normal file path and NULL args continue working */
    session_reset_responses(&session);
    reset_loader_spy();
    req.command_id = 20;
    req.content.app_start_request.name = "NFC";
    req.content.app_start_request.args = "/ext/nfc/card.nfc";
    start_handler->message_handler(&req, start_handler->context);

    assert(g_loader_start_calls == 1);
    assert(strcmp(g_last_loader_args, "/ext/nfc/card.nfc") == 0);
    assert(session.response_count == 1);
    assert(session.responses[0].command_status == PB_CommandStatus_OK);

    session_reset_responses(&session);
    reset_loader_spy();
    req.command_id = 21;
    req.content.app_start_request.name = "NFC";
    req.content.app_start_request.args = NULL;
    start_handler->message_handler(&req, start_handler->context);

    assert(g_loader_start_calls == 1);
    assert(g_last_loader_args_was_null);
    assert(session.response_count == 1);
    assert(session.responses[0].command_status == PB_CommandStatus_OK);

    rpc_system_app_free(rpc_app);
    printf("PASS test_rpc_start_process_args\n");
}

static void test_loader_cli_open_args(void) {
    /* Forged RPC arguments over CLI must be rejected before loader_start */
    const char* blocked_cases[] = {
        "open NFC \"RPC 12345678\"",
        "open NFC RPC 12345678",
        "open NFC RPC12345678",
        "open NFC RPC\t12345678",
        "open NFC RPC",
    };

    for(size_t i = 0; i < COUNT_OF(blocked_cases); i++) {
        reset_loader_spy();
        FuriString* args = furi_string_alloc_set_str(blocked_cases[i]);
        test_invoke_loader_cli(NULL, args, NULL);
        furi_string_free(args);

        assert(g_loader_start_calls == 0);
        assert(g_record_open_count == 0);
    }

    /* Normal file path launch works */
    reset_loader_spy();
    FuriString* valid_path = furi_string_alloc_set_str("open NFC /ext/nfc/card.nfc");
    test_invoke_loader_cli(NULL, valid_path, NULL);
    furi_string_free(valid_path);

    assert(g_loader_start_calls == 1);
    assert(strcmp(g_last_loader_app, "NFC") == 0);
    assert(!g_last_loader_args_was_null);
    assert(strcmp(g_last_loader_args, "/ext/nfc/card.nfc") == 0);
    assert(g_record_open_count == 0);

    /* Launch with no extra args works */
    reset_loader_spy();
    FuriString* no_args = furi_string_alloc_set_str("open NFC");
    test_invoke_loader_cli(NULL, no_args, NULL);
    furi_string_free(no_args);

    assert(g_loader_start_calls == 1);
    assert(strcmp(g_last_loader_app, "NFC") == 0);
    assert(g_last_loader_args_was_null);
    assert(g_record_open_count == 0);

    printf("PASS test_loader_cli_open_args\n");
}

static void test_rpc_app_pointer_validation(void) {
    RpcSession session1 = {0};
    RpcSession session2 = {0};
    RpcAppSystem* app1 = rpc_system_app_alloc(&session1);
    RpcAppSystem* app2 = rpc_system_app_alloc(&session2);
    assert(app1 && app2);

    /* Legitimate active instance works across all public APIs */
    rpc_system_app_set_callback(app1, test_app_callback, NULL);
    rpc_system_app_send_started(app1);
    assert(session1.response_count == 1);
    assert(session1.responses[0].app_state == PB_App_AppState_APP_STARTED);

    rpc_system_app_set_error_code(app1, 7);
    rpc_system_app_set_error_text(app1, "sample");
    rpc_system_app_error_reset(app1);

    const uint8_t data[3] = {1, 2, 3};
    rpc_system_app_exchange_data(app1, data, sizeof(data));
    assert(session1.response_count == 2);

    /* Trigger an event so rpc_system_app_confirm has a pending command */
    const RpcHandler* exit_handler = session_find_handler(&session1, PB_Main_app_exit_request_tag);
    assert(exit_handler);
    g_callback_calls = 0;
    PB_Main exit_req = PB_Main_init_default;
    exit_req.command_id = 99;
    exit_req.which_content = PB_Main_app_exit_request_tag;
    exit_handler->message_handler(&exit_req, exit_handler->context);
    assert(g_callback_calls == 1);
    assert(g_last_event_type == RpcAppEventTypeAppExit);

    rpc_system_app_confirm(app1, true);
    assert(session1.response_count == 3);
    assert(session1.responses[2].command_id == 99);
    assert(session1.responses[2].command_status == PB_CommandStatus_OK);

    rpc_system_app_send_exited(app1);
    assert(session1.response_count == 4);
    assert(session1.responses[3].app_state == PB_App_AppState_APP_CLOSED);

    /* Clear callback before freeing app1 */
    rpc_system_app_set_callback(app1, NULL, NULL);

    /* Unregistered forged stack pointer must fail safely in all 8 APIs */
    uint8_t canary[128];
    memset(canary, 0x5A, sizeof(canary));

    AbortFn all_apis[] = {
        call_set_callback,
        call_send_started,
        call_send_exited,
        call_confirm,
        call_set_error_code,
        call_set_error_text,
        call_error_reset,
        call_exchange_data,
    };

    for(size_t i = 0; i < COUNT_OF(all_apis); i++) {
        assert_aborts(all_apis[i], &canary);
        assert_aborts(all_apis[i], NULL);
    }

    for(size_t i = 0; i < sizeof(canary); i++) {
        assert(canary[i] == 0x5A);
    }

    /* Free app1: app1 becomes invalid while app2 stays valid */
    RpcAppSystem* freed_app1 = app1;
    rpc_system_app_free(app1);

    for(size_t i = 0; i < COUNT_OF(all_apis); i++) {
        assert_aborts(all_apis[i], freed_app1);
    }

    rpc_system_app_set_callback(app2, test_app_callback, NULL);
    rpc_system_app_send_started(app2);
    assert(session2.response_count == 1);
    rpc_system_app_set_callback(app2, NULL, NULL);
    rpc_system_app_free(app2);

    printf("PASS test_rpc_app_pointer_validation\n");
}

int main(void) {
    test_rpc_start_process_args();
    test_loader_cli_open_args();
    test_rpc_app_pointer_validation();
    return 0;
}

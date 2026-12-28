#include "coproc_i.h"
#include <expansion/expansion_module_present.h>

#include <assert.h>
#include <stdio.h>

/* ---- Mock Furi primitives ---- */

struct FuriMutex {
    int locked;
};

struct FuriEventFlag {
    uint32_t flags;
};

static size_t g_event_flag_allocs = 0;
static size_t g_event_flag_frees = 0;
static uint32_t g_tick = 1000;

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    UNUSED(type);
    FuriMutex* m = calloc(1, sizeof(FuriMutex));
    assert(m);
    return m;
}

void furi_mutex_free(FuriMutex* mutex) {
    free(mutex);
}

FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    UNUSED(timeout);
    assert(!mutex->locked);
    mutex->locked = 1;
    return FuriStatusOk;
}

FuriStatus furi_mutex_release(FuriMutex* mutex) {
    assert(mutex->locked);
    mutex->locked = 0;
    return FuriStatusOk;
}

FuriEventFlag* furi_event_flag_alloc(void) {
    g_event_flag_allocs++;
    FuriEventFlag* ef = calloc(1, sizeof(FuriEventFlag));
    assert(ef);
    return ef;
}

void furi_event_flag_free(FuriEventFlag* instance) {
    g_event_flag_frees++;
    free(instance);
}

uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags) {
    instance->flags |= flags;
    return instance->flags;
}

uint32_t furi_event_flag_clear(FuriEventFlag* instance, uint32_t flags) {
    uint32_t prev = instance->flags;
    instance->flags &= ~flags;
    return prev;
}

uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout) {
    UNUSED(options);
    if(instance->flags & flags) {
        uint32_t matched = instance->flags & flags;
        instance->flags &= ~matched;
        return matched;
    }
    g_tick += timeout;
    return 0xFFFFFFFEUL; // FuriFlagErrorTimeout
}

uint32_t furi_get_tick(void) {
    return g_tick;
}

uint32_t furi_ms_to_ticks(uint32_t ms) {
    return ms;
}

/* ---- Mock Expansion service ---- */

struct Expansion {
    int dummy;
};

static struct Expansion g_expansion;
static Coproc* g_coproc = NULL;
static bool g_connected = false;
static uint32_t g_conn_gen = 0;
static uint32_t g_baud_rate = 0;
volatile uint32_t expansion_coproc_event_mask = 0;

typedef enum {
    SendBehaviorTimeout,
    SendBehaviorRespondOk,
    SendBehaviorRespondOversized,
    SendBehaviorSendFail,
} SendBehavior;

static SendBehavior g_send_behavior = SendBehaviorTimeout;
static size_t g_send_calls = 0;
static uint16_t g_last_job_id = 0;
static uint8_t g_last_task = 0;
static uint8_t g_last_window = 0;
static uint8_t g_last_input[16];
static size_t g_last_input_len = 0;
static uint8_t g_reply_payload[64];
static size_t g_reply_len = 0;

/* ---- Mock pubsub: remembers the last event ---- */

struct FuriPubSub {
    int dummy;
};

static struct FuriPubSub g_pubsub;
static size_t g_event_count = 0;
static uint8_t g_event_task = 0;
static uint8_t g_event_data[32];
static size_t g_event_size = 0;

FuriPubSub* furi_pubsub_alloc(void) {
    return &g_pubsub;
}

void furi_pubsub_publish(FuriPubSub* pubsub, void* message) {
    assert(pubsub == &g_pubsub);
    const CoprocEvent* event = message;
    assert(event->data_size <= sizeof(g_event_data));
    g_event_count++;
    g_event_task = event->task_type;
    g_event_size = event->data_size;
    memcpy(g_event_data, event->data, event->data_size);
}

bool expansion_is_module_present(void) {
    return g_connected;
}

bool expansion_is_connection_established(void) {
    return g_connected;
}

uint32_t expansion_get_connection_generation(void) {
    return g_conn_gen;
}

uint32_t expansion_get_connection_baud_rate(void) {
    return g_baud_rate;
}

bool expansion_is_connected(Expansion* instance) {
    UNUSED(instance);
    return g_connected;
}

static void deliver(
    uint16_t job_id,
    uint8_t task_type,
    bool is_event,
    const uint8_t* data,
    size_t data_size) {
    coproc_handle_message(&(const ExpansionCoprocMessage){
        .job_id = job_id,
        .task_type = task_type,
        .is_event = is_event,
        .data = data,
        .data_size = data_size,
    });
}

bool expansion_coproc_send_windowed(
    Expansion* instance,
    uint16_t job_id,
    uint8_t task_type,
    const uint8_t* data,
    size_t data_size,
    uint8_t window) {
    UNUSED(instance);
    g_send_calls++;
    g_last_job_id = job_id;
    g_last_task = task_type;
    g_last_window = window;
    g_last_input_len = data_size < sizeof(g_last_input) ? data_size : sizeof(g_last_input);
    memcpy(g_last_input, data, g_last_input_len);

    if(g_send_behavior == SendBehaviorSendFail) {
        return false;
    }
    if(g_send_behavior == SendBehaviorRespondOk) {
        deliver(job_id, task_type, false, g_reply_payload, g_reply_len);
    } else if(g_send_behavior == SendBehaviorRespondOversized) {
        uint8_t big[16] = {0};
        deliver(job_id, task_type, false, big, sizeof(big));
    }
    return true;
}

void* furi_record_open(const char* name) {
    if(strcmp(name, RECORD_EXPANSION) == 0) return &g_expansion;
    if(strcmp(name, RECORD_COPROC) == 0) return g_coproc;
    assert(false && "unexpected record");
    return NULL;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

void furi_record_create(const char* name, void* data) {
    if(strcmp(name, RECORD_COPROC) == 0) {
        g_coproc = data;
    }
}

/* Declaration from coproc.c */
void coproc_srv_on_system_start(void);

static void connect_module_baud(uint32_t baud_rate) {
    g_conn_gen++;
    g_baud_rate = baud_rate;
    g_connected = true;
}

static void connect_module(void) {
    connect_module_baud(1843200UL);
}

static void disconnect_module(void) {
    g_connected = false;
    g_baud_rate = 0;
}

static uint8_t g_hello_window = 0;
static uint8_t g_hello_features = 0;

static void send_hello(
    uint8_t proto,
    uint8_t maj,
    uint8_t min,
    uint8_t pat,
    uint32_t task_mask,
    uint16_t max_payload,
    uint32_t baud_rate) {
    uint8_t buf[COPROC_HELLO_FULL_SIZE] = {
        proto,
        maj,
        min,
        pat,
        (uint8_t)(task_mask & 0xFFU),
        (uint8_t)((task_mask >> 8) & 0xFFU),
        (uint8_t)((task_mask >> 16) & 0xFFU),
        (uint8_t)((task_mask >> 24) & 0xFFU),
        (uint8_t)(max_payload & 0xFFU),
        (uint8_t)((max_payload >> 8) & 0xFFU),
        g_hello_window,
        g_hello_features,
        (uint8_t)(baud_rate & 0xFFU),
        (uint8_t)((baud_rate >> 8) & 0xFFU),
        (uint8_t)((baud_rate >> 16) & 0xFFU),
        (uint8_t)((baud_rate >> 24) & 0xFFU),
    };
    deliver(0, COPROC_TASK_HELLO, false, buf, sizeof(buf));
}

static void test_hello_decode(void) {
    CoprocCapabilities caps;
    uint8_t short_buf[11] = {COPROC_PROTOCOL_VERSION};
    assert(!coproc_hello_decode(NULL, 16, &caps));
    assert(!coproc_hello_decode(short_buf, sizeof(short_buf), &caps));

    uint8_t old_proto[12] = {1, 1, 0, 0, 0x1F, 0, 0, 0, 0x00, 0x10, 0, 0};
    assert(!coproc_hello_decode(old_proto, sizeof(old_proto), &caps));

    uint8_t min_buf[12] = {2, 1, 2, 3, 0x17, 0, 0, 0, 0x00, 0x10, 0, 0};
    assert(coproc_hello_decode(min_buf, sizeof(min_buf), &caps));
    assert(caps.protocol_version == 2);
    assert(caps.fw_major == 1 && caps.fw_minor == 2 && caps.fw_patch == 3);
    assert(caps.task_mask == 0x17U);
    assert(caps.max_payload == 4096U);
    assert(caps.baud_rate == 0U);

    uint8_t full_buf[16] = {
        2,
        1,
        0,
        0,
        0x1F,
        0,
        0,
        0,
        0x00,
        0x10,
        0,
        0,
        0x80,
        0x84,
        0x1E,
        0x00,
    };
    assert(coproc_hello_decode(full_buf, sizeof(full_buf), &caps));
    assert(caps.baud_rate == 2000000UL);
    printf("[PASS] test_hello_decode\n");
}

static void test_stock_vgm_detection_and_fallback(void) {
    disconnect_module();
    assert(!coproc_is_available(g_coproc));
    assert(!coproc_supports(g_coproc, CoprocTaskGpio));

    /* Stock VGM 0.1.0 connects: establishes link, never sends COPROC_TASK_HELLO */
    connect_module();
    assert(coproc_is_available(g_coproc));
    assert(!coproc_supports(g_coproc, CoprocTaskGpio));
    assert(!coproc_supports(g_coproc, CoprocTaskCrc32));

    CoprocCapabilities caps;
    assert(!coproc_get_capabilities(g_coproc, &caps));
    assert(!coproc_module_is_outdated(g_coproc));

    /* GPIO fails fast without sending any frame over UART */
    g_send_calls = 0;
    uint8_t req[COPROC_GPIO_RECORD_SIZE] = {CoprocGpioOpRead, 16, 0};
    uint8_t resp[COPROC_GPIO_RECORD_SIZE] = {0};
    size_t resp_size = sizeof(resp);
    bool offloaded = true;
    assert(!coproc_run(
        g_coproc, CoprocTaskGpio, req, sizeof(req), resp, &resp_size, 500, &offloaded));
    assert(!offloaded);
    assert(g_send_calls == 0);

    /* CRC32 falls back locally without sending any frame over UART */
    const uint8_t msg[] = "flipware";
    uint8_t crc_out[4] = {0};
    size_t crc_size = sizeof(crc_out);
    assert(coproc_run(
        g_coproc, CoprocTaskCrc32, msg, sizeof(msg) - 1, crc_out, &crc_size, 500, &offloaded));
    assert(!offloaded);
    assert(g_send_calls == 0);
    assert(crc_size == 4);
    printf("[PASS] test_stock_vgm_detection_and_fallback\n");
}

static void test_flipware_vgm_hello_and_hotswap(void) {
    connect_module();
    const uint32_t mask = (1UL << CoprocTaskCrc32) | (1UL << CoprocTaskGpio);
    send_hello(2, 1, 0, 0, mask, 4096, 2000000);

    assert(coproc_supports(g_coproc, CoprocTaskCrc32));
    assert(coproc_supports(g_coproc, CoprocTaskGpio));
    assert(!coproc_supports(g_coproc, CoprocTaskCompressHeatshrink));
    assert(!coproc_supports(g_coproc, CoprocTaskHidInject));

    CoprocCapabilities caps;
    assert(coproc_get_capabilities(g_coproc, &caps));
    assert(caps.fw_major == 1 && caps.fw_minor == 0 && caps.fw_patch == 0);
    assert(caps.protocol_version == 2);
    assert(caps.baud_rate == 2000000UL);

    /* Offload GPIO succeeds */
    g_send_behavior = SendBehaviorRespondOk;
    g_reply_payload[0] = CoprocGpioStatusOk;
    g_reply_payload[1] = 1;
    g_reply_payload[2] = 0;
    g_reply_len = 3;
    g_send_calls = 0;

    uint8_t req[3] = {CoprocGpioOpRead, 16, 0};
    uint8_t resp[3] = {0};
    size_t resp_size = sizeof(resp);
    bool offloaded = false;
    assert(
        coproc_run(g_coproc, CoprocTaskGpio, req, sizeof(req), resp, &resp_size, 500, &offloaded));
    assert(offloaded);
    assert(g_send_calls == 1);
    assert(resp_size == 3 && resp[0] == CoprocGpioStatusOk && resp[1] == 1);

    /* Disconnect and reconnect a stock VGM (no hello): stale caps must be invalidated */
    disconnect_module();
    assert(!coproc_supports(g_coproc, CoprocTaskGpio));
    connect_module();
    assert(coproc_is_available(g_coproc));
    assert(!coproc_supports(g_coproc, CoprocTaskGpio));
    assert(!coproc_get_capabilities(g_coproc, &caps));
    printf("[PASS] test_flipware_vgm_hello_and_hotswap\n");
}

static void test_repeated_timeouts_zero_leaks(void) {
    connect_module();
    send_hello(2, 1, 0, 0, (1UL << CoprocTaskGpio), 4096, 2000000);

    const size_t allocs_before = g_event_flag_allocs;
    const size_t frees_before = g_event_flag_frees;
    assert(allocs_before == 1);
    assert(frees_before == 0);

    g_send_behavior = SendBehaviorTimeout;
    uint8_t req[3] = {CoprocGpioOpRead, 16, 0};
    uint8_t resp[3] = {0};

    for(int i = 0; i < 500; i++) {
        size_t resp_size = sizeof(resp);
        bool offloaded = true;
        assert(!coproc_run(
            g_coproc, CoprocTaskGpio, req, sizeof(req), resp, &resp_size, 10, &offloaded));
        assert(!offloaded);

        /* Deliver a stale late response for the timed-out job_id */
        uint8_t stale[3] = {0xAA, 0xBB, 0xCC};
        deliver(g_last_job_id, CoprocTaskGpio, false, stale, sizeof(stale));
    }

    /* Zero new event flag allocations or leaks across 500 timeouts */
    assert(g_event_flag_allocs == allocs_before);
    assert(g_event_flag_frees == frees_before);

    /* Subsequent normal request still succeeds cleanly */
    g_send_behavior = SendBehaviorRespondOk;
    g_reply_payload[0] = CoprocGpioStatusOk;
    g_reply_payload[1] = 0;
    g_reply_payload[2] = 0;
    g_reply_len = 3;
    size_t resp_size = sizeof(resp);
    bool offloaded = false;
    assert(
        coproc_run(g_coproc, CoprocTaskGpio, req, sizeof(req), resp, &resp_size, 100, &offloaded));
    assert(offloaded);

    /* Oversized reply falls back cleanly */
    g_send_behavior = SendBehaviorRespondOversized;
    resp_size = sizeof(resp);
    offloaded = true;
    assert(!coproc_run(
        g_coproc, CoprocTaskGpio, req, sizeof(req), resp, &resp_size, 100, &offloaded));
    assert(!offloaded);

    printf("[PASS] test_repeated_timeouts_zero_leaks (500 timeouts, 0 allocations)\n");
}

static void test_legacy_v1_vgm_compatibility(void) {
    /* Flipware VGM v1 / FlipperEmu connects at 2 Mbaud without sending hello */
    connect_module_baud(2000000UL);
    assert(coproc_is_available(g_coproc));
    assert(coproc_supports(g_coproc, CoprocTaskCrc32));
    assert(coproc_supports(g_coproc, CoprocTaskCompressHeatshrink));
    assert(coproc_supports(g_coproc, CoprocTaskDecompressHeatshrink));
    assert(coproc_supports(g_coproc, CoprocTaskGpio));

    CoprocCapabilities caps;
    assert(coproc_get_capabilities(g_coproc, &caps));
    assert(caps.protocol_version == 1);
    assert(caps.baud_rate == 2000000UL);
    assert(caps.window == 1 && !caps.features);
    assert(caps.task_mask == 0x1FU);
    assert(coproc_module_is_outdated(g_coproc));

    /* Offload GPIO succeeds over v1 link */
    g_send_behavior = SendBehaviorRespondOk;
    g_reply_payload[0] = CoprocGpioStatusOk;
    g_reply_payload[1] = 1;
    g_reply_payload[2] = 0;
    g_reply_len = 3;
    g_send_calls = 0;

    uint8_t req[3] = {CoprocGpioOpRead, 16, 0};
    uint8_t resp[3] = {0};
    size_t resp_size = sizeof(resp);
    bool offloaded = false;
    assert(
        coproc_run(g_coproc, CoprocTaskGpio, req, sizeof(req), resp, &resp_size, 500, &offloaded));
    assert(offloaded);
    assert(g_send_calls == 1);

    /* A subsequent v2 hello overrides the v1 fallback with exact task_mask */
    send_hello(2, 1, 2, 3, (1UL << CoprocTaskCrc32), 4096, 2000000);
    assert(coproc_get_capabilities(g_coproc, &caps));
    assert(caps.protocol_version == 2);
    assert(!coproc_module_is_outdated(g_coproc));
    assert(coproc_supports(g_coproc, CoprocTaskCrc32));
    assert(!coproc_supports(g_coproc, CoprocTaskGpio));

    /* Hot-swap to stock VGM (1,843,200 baud, no hello) disables offload */
    disconnect_module();
    connect_module();
    assert(!coproc_supports(g_coproc, CoprocTaskCrc32));
    assert(!coproc_supports(g_coproc, CoprocTaskGpio));
    printf("[PASS] test_legacy_v1_vgm_compatibility\n");
}

/* The expansion worker moves the connection generation at the handshake, on
 * the same thread that later delivers the hello, but the control thread only
 * marks the connection established afterwards. A hello that lands in between
 * must still count once the connection is established. */
static void test_hello_before_connection_established(void) {
    disconnect_module();
    g_conn_gen++;
    g_baud_rate = 1843200UL;
    g_connected = false;

    const uint32_t mask = 1UL << CoprocTaskCrc32;
    send_hello(2, 1, 1, 0, mask, 4096, 1843200UL);
    assert(!coproc_supports(g_coproc, CoprocTaskCrc32));

    g_connected = true;
    assert(coproc_supports(g_coproc, CoprocTaskCrc32));
    CoprocCapabilities caps;
    assert(coproc_get_capabilities(g_coproc, &caps));
    assert(caps.fw_minor == 1);

    disconnect_module();
    printf("[PASS] test_hello_before_connection_established\n");
}

/* The window counts only with its feature bit, and a job that the module can't
 * hold is never sent. */
static void test_window_and_max_payload(void) {
    connect_module();
    CoprocCapabilities caps;
    const uint8_t input[33] = {0};
    uint8_t crc[4];
    size_t crc_size = sizeof(crc);
    bool offloaded = false;

    g_hello_window = 8;
    g_hello_features = 0;
    send_hello(2, 1, 0, 0, 1UL << CoprocTaskCrc32, 32, 2000000);
    assert(coproc_get_capabilities(g_coproc, &caps));
    assert(caps.window == 1);

    g_hello_features = COPROC_FEATURE_WINDOW;
    send_hello(2, 1, 0, 0, 1UL << CoprocTaskCrc32, 32, 2000000);
    g_send_behavior = SendBehaviorRespondOk;
    g_reply_len = 4;
    g_send_calls = 0;
    assert(coproc_run(g_coproc, CoprocTaskCrc32, input, 32, crc, &crc_size, 500, &offloaded));
    assert(offloaded && g_send_calls == 1 && g_last_window == 8);

    crc_size = sizeof(crc);
    assert(coproc_run(g_coproc, CoprocTaskCrc32, input, 33, crc, &crc_size, 500, &offloaded));
    assert(!offloaded && g_send_calls == 1);

    disconnect_module();
    printf("[PASS] test_window_and_max_payload\n");
}

static void test_events(void) {
    /* Asking without a module counts, and is sent when one comes */
    assert(!coproc_events_enable(g_coproc, CoprocTaskGpio, true));
    assert(expansion_coproc_event_mask == (1UL << CoprocTaskGpio));

    connect_module();
    g_event_count = 0;
    g_hello_window = 8;
    g_hello_features = COPROC_FEATURE_WINDOW | COPROC_FEATURE_EVENTS;
    const uint32_t mask = (1UL << CoprocTaskEvents) | (1UL << CoprocTaskGpio) |
                          (1UL << CoprocTaskHidInject);
    send_hello(2, 1, 0, 0, mask, 4096, 2000000);
    assert(g_event_count == 1 && g_event_task == COPROC_TASK_HELLO);
    assert(g_event_size == sizeof(CoprocCapabilities));
    assert(((const CoprocCapabilities*)g_event_data)->task_mask == mask);

    /* The module accepts GPIO and not HID */
    g_send_behavior = SendBehaviorRespondOk;
    memcpy(g_reply_payload, (uint8_t[]){1 << CoprocTaskGpio, 0, 0, 0}, 4);
    g_reply_len = 4;
    assert(coproc_events_enable(g_coproc, CoprocTaskGpio, true));
    assert(g_last_task == CoprocTaskEvents && g_last_input_len == 4);
    assert(g_last_input[0] == 1 << CoprocTaskGpio);
    assert(!coproc_events_enable(g_coproc, CoprocTaskHidInject, true));
    assert(g_last_input[0] == ((1 << CoprocTaskGpio) | (1 << CoprocTaskHidInject)));

    const uint8_t edge[COPROC_GPIO_EDGE_RECORD_SIZE] = {16, 1, 0x10, 0x20, 0x30, 0x40};
    deliver(77, CoprocTaskGpio, true, edge, sizeof(edge));
    assert(g_event_count == 2 && g_event_task == CoprocTaskGpio);
    assert(g_event_size == sizeof(edge) && !memcmp(g_event_data, edge, sizeof(edge)));

    /* An event never ends a job, even with its id */
    g_send_behavior = SendBehaviorTimeout;
    deliver(g_last_job_id, CoprocTaskGpio, true, edge, sizeof(edge));
    assert(!g_coproc->pending_event->flags);

    /* Each user that asked has to stop asking */
    g_send_calls = 0;
    coproc_events_enable(g_coproc, CoprocTaskGpio, false);
    assert(expansion_coproc_event_mask & (1UL << CoprocTaskGpio));
    coproc_events_enable(g_coproc, CoprocTaskGpio, false);
    coproc_events_enable(g_coproc, CoprocTaskHidInject, false);
    assert(expansion_coproc_event_mask == 0 && g_send_calls == 0);

    disconnect_module();
    printf("[PASS] test_events\n");
}

int main(void) {
    coproc_srv_on_system_start();
    assert(g_coproc != NULL);

    test_hello_decode();
    test_stock_vgm_detection_and_fallback();
    test_legacy_v1_vgm_compatibility();
    test_flipware_vgm_hello_and_hotswap();
    test_hello_before_connection_established();
    test_repeated_timeouts_zero_leaks();
    test_window_and_max_payload();
    test_events();

    furi_mutex_free(g_coproc->job_mutex);
    furi_mutex_free(g_coproc->pending_mutex);
    furi_event_flag_free(g_coproc->pending_event);
    free(g_coproc);

    printf("All coproc host tests passed!\n");
    return 0;
}

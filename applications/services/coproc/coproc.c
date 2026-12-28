#include "coproc_i.h"

#include <expansion/expansion_module_present.h>
#include <lib/toolbox/crc32_calc.h>
#include <lib/toolbox/compress.h>

#define TAG "Coproc"

#define COPROC_EVENTS_TIMEOUT_MS (500UL)

// Default local fallbacks, wired to the firmware's existing crc32/compress
// utilities so behavior is unchanged when no module is connected. See
// coproc.h for why CoprocTaskCrc32 in particular is a pipeline smoke test,
// not a speed win.

static bool coproc_fallback_crc32(
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    void* context) {
    UNUSED(context);
    if(*output_size < sizeof(uint32_t)) return false;

    const uint32_t crc = crc32_calc_buffer(0, input, input_size);
    memcpy(output, &crc, sizeof(crc));
    *output_size = sizeof(crc);
    return true;
}

static bool coproc_fallback_heatshrink(
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    void* context) {
    Compress* compress =
        compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    size_t result_size = 0;
    const bool success =
        context ? compress_encode(
                      compress, (uint8_t*)input, input_size, output, *output_size, &result_size) :
                  compress_decode(
                      compress, (uint8_t*)input, input_size, output, *output_size, &result_size);
    compress_free(compress);

    if(success) *output_size = result_size;
    return success;
}

_Static_assert(
    sizeof(CoprocCapabilities) == COPROC_HELLO_FULL_SIZE,
    "CoprocCapabilities must match wire layout");

bool coproc_hello_decode(const uint8_t* data, size_t data_size, CoprocCapabilities* out) {
    if(!data || !out || data_size < COPROC_HELLO_MIN_SIZE || data[0] < COPROC_PROTOCOL_VERSION) {
        return false;
    }

    out->baud_rate = 0; // may be missing
    memcpy(
        out,
        data,
        data_size >= COPROC_HELLO_FULL_SIZE ? COPROC_HELLO_FULL_SIZE : COPROC_HELLO_MIN_SIZE);
    if(!(out->features & COPROC_FEATURE_WINDOW) || !out->window) out->window = 1;
    return true;
}

static Coproc* coproc_instance = NULL;

static void coproc_publish(uint8_t task_type, const void* data, size_t data_size) {
    CoprocEvent event = {.task_type = task_type, .data = data, .data_size = data_size};
    furi_pubsub_publish(coproc_instance->pubsub, &event);
}

void coproc_handle_message(const ExpansionCoprocMessage* message) {
    Coproc* instance = coproc_instance;
    if(!instance) return;

    if(message->is_event) {
        coproc_publish(message->task_type, message->data, message->data_size);
        return;
    }

    const uint16_t job_id = message->job_id;
    const size_t data_size = message->data_size;
    bool is_error = message->is_error;

    // job_id == 0 is reserved for the module's unsolicited capability hello
    // announcement sent after baud-rate negotiation.
    if(job_id == 0) {
        CoprocCapabilities caps;
        if(!is_error && coproc_hello_decode(message->data, data_size, &caps)) {
            furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);
            instance->capabilities = caps;
            instance->capabilities_gen = expansion_get_connection_generation();
            furi_mutex_release(instance->pending_mutex);
            FURI_LOG_I(
                TAG,
                "Hello %u.%u.%u m=%lx",
                caps.fw_major,
                caps.fw_minor,
                caps.fw_patch,
                (unsigned long)caps.task_mask);
            coproc_publish(COPROC_TASK_HELLO, &caps, sizeof(caps));
        }
        return;
    }

    furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);

    if(instance->pending_job_id == job_id) {
        // A result bigger than the caller's buffer would otherwise be cut
        // short and reported as success; treat it as a failure instead so
        // coproc_run() falls back to the local implementation.
        if(data_size > instance->pending_output_capacity) {
            FURI_LOG_W(
                TAG,
                "Result %zu B > buffer %zu B, falling back",
                data_size,
                instance->pending_output_capacity);
            is_error = true;
        }
        const size_t copy_size = is_error ? 0 : data_size;
        if(!is_error && instance->pending_output) {
            memcpy(instance->pending_output, message->data, copy_size);
        }
        instance->pending_result_size = copy_size;
        instance->pending_result_success = !is_error;
        instance->pending_delivered = true;

        // Signal while holding pending_mutex (furi_event_flag_set is
        // non-blocking) so a timed-out job retired under pending_mutex can
        // never race with waking the next caller's wait.
        furi_event_flag_set(instance->pending_event, COPROC_PENDING_EVENT);
        furi_mutex_release(instance->pending_mutex);
        return;
    }

    // Stale result for a job coproc_run() already gave up waiting on - drop it.
    furi_mutex_release(instance->pending_mutex);
}

// Runs once as a system start hook. The service never had work of its own:
// coproc_run() and the expansion callback run on their callers' threads and
// share this struct through its mutexes, so an idle thread (1 KB stack plus
// thread object and queue) bought nothing.
void coproc_srv_on_system_start(void) {
    Coproc* instance = calloc(1, sizeof(Coproc));

    instance->job_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->pending_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->pending_event = furi_event_flag_alloc();

    instance->pubsub = furi_pubsub_alloc();
    instance->expansion = furi_record_open(RECORD_EXPANSION);

    coproc_register_fallback(instance, CoprocTaskCrc32, coproc_fallback_crc32, NULL);
    coproc_register_fallback(
        instance, CoprocTaskCompressHeatshrink, coproc_fallback_heatshrink, (void*)1);
    coproc_register_fallback(
        instance, CoprocTaskDecompressHeatshrink, coproc_fallback_heatshrink, NULL);

    // A module that connected before this gets its hello lost; that doesn't
    // happen, since one can't be detected this early in the start.
    coproc_instance = instance;
    furi_record_create(RECORD_COPROC, instance);
}

bool coproc_is_available(Coproc* instance) {
    furi_check(instance);
    return expansion_is_connected(instance->expansion);
}

// Flipware VGM protocol v1 (and FlipperEmu's emulated VGM) negotiates 2 Mbaud
// without sending COPROC_TASK_HELLO, whereas stock VGM 0.1.0 negotiates
// 1,843,200 baud. Treat 2 Mbaud modules without a v2 hello as protocol v1.
#define COPROC_LEGACY_V1_BAUD_RATE   (2000000UL)
#define COPROC_LEGACY_V1_TASK_MASK   ((1UL << (CoprocTaskGpio + 1)) - 1UL)
#define COPROC_LEGACY_V1_MAX_PAYLOAD (4096U)

bool coproc_get_capabilities(Coproc* instance, CoprocCapabilities* out) {
    if(!instance || !out || !expansion_is_connection_established()) return false;
    const uint32_t gen = expansion_get_connection_generation();
    if(gen == 0) return false;

    furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);
    const bool valid = instance->capabilities_gen == gen;
    if(valid) {
        *out = instance->capabilities;
    }
    furi_mutex_release(instance->pending_mutex);
    if(valid) return true;

    if(expansion_get_connection_baud_rate() == COPROC_LEGACY_V1_BAUD_RATE) {
        *out = (CoprocCapabilities){
            .protocol_version = 1,
            .task_mask = COPROC_LEGACY_V1_TASK_MASK,
            .max_payload = COPROC_LEGACY_V1_MAX_PAYLOAD,
            .window = 1,
            .baud_rate = COPROC_LEGACY_V1_BAUD_RATE,
        };
        return true;
    }
    return false;
}

static bool coproc_caps_supports(const CoprocCapabilities* caps, CoprocTaskType task) {
    return task < CoprocTaskCount && (caps->task_mask & (1UL << (uint32_t)task)) != 0;
}

bool coproc_supports(Coproc* instance, CoprocTaskType task) {
    furi_check(instance);
    CoprocCapabilities caps;
    return coproc_get_capabilities(instance, &caps) && coproc_caps_supports(&caps, task);
}

bool coproc_module_is_outdated(Coproc* instance) {
    furi_check(instance);
    CoprocCapabilities caps;
    return coproc_get_capabilities(instance, &caps) &&
           caps.protocol_version < COPROC_PROTOCOL_VERSION;
}

FuriPubSub* coproc_get_pubsub(Coproc* instance) {
    furi_check(instance);
    return instance->pubsub;
}

bool coproc_events_enable(Coproc* instance, CoprocTaskType task, bool enable) {
    furi_check(instance);
    furi_check(task < CoprocTaskCount);

    furi_mutex_acquire(instance->job_mutex, FuriWaitForever);
    furi_check(enable || instance->event_users[task]);
    instance->event_users[task] += enable ? 1 : -1;
    uint32_t mask = 0;
    for(size_t i = 0; i < CoprocTaskCount; i++) {
        if(instance->event_users[i]) mask |= 1UL << i;
    }
    expansion_coproc_event_mask = mask;
    furi_mutex_release(instance->job_mutex);

    // Nothing to send when it isn't wanted any more: the next such event is
    // refused, and with that the module stops.
    if(!enable) return false;

    size_t size = sizeof(mask);
    return coproc_run(
               instance,
               CoprocTaskEvents,
               (const uint8_t*)&mask,
               sizeof(mask),
               (uint8_t*)&mask,
               &size,
               COPROC_EVENTS_TIMEOUT_MS,
               NULL) &&
           size == sizeof(mask) && (mask & (1UL << task));
}

void coproc_register_fallback(
    Coproc* instance,
    CoprocTaskType task,
    CoprocFallbackFn fn,
    void* context) {
    furi_check(instance);
    furi_check(task < CoprocTaskCount);

    instance->fallbacks[task] = fn;
    instance->fallback_contexts[task] = context;
}

bool coproc_run(
    Coproc* instance,
    CoprocTaskType task,
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    uint32_t timeout_ms,
    bool* was_offloaded) {
    furi_check(instance);
    furi_check(output_size);
    furi_check(task < CoprocTaskCount);

    if(was_offloaded) *was_offloaded = false;

    furi_mutex_acquire(instance->job_mutex, FuriWaitForever);

    bool offloaded = false;
    bool delivered = false;
    bool attempted = false;
    const uint32_t start_tick = furi_get_tick();

    CoprocCapabilities caps;
    if(coproc_get_capabilities(instance, &caps) && coproc_caps_supports(&caps, task) &&
       input_size <= caps.max_payload) {
        attempted = true;
        // job_mutex-serialized, so a plain increment is safe; skip 0, which
        // means "no job pending" in pending_job_id and is reserved for hello.
        do {
            instance->next_job_id++;
        } while(instance->next_job_id == 0);
        const uint16_t job_id = instance->next_job_id;

        furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);
        furi_event_flag_clear(instance->pending_event, COPROC_PENDING_EVENT);
        instance->pending_job_id = job_id;
        instance->pending_output = output;
        instance->pending_output_capacity = *output_size;
        instance->pending_result_size = 0;
        instance->pending_result_success = false;
        instance->pending_delivered = false;
        furi_mutex_release(instance->pending_mutex);

        const bool sent = expansion_coproc_send_windowed(
            instance->expansion, job_id, (uint8_t)task, input, input_size, caps.window);

        if(sent) {
            furi_event_flag_wait(
                instance->pending_event,
                COPROC_PENDING_EVENT,
                FuriFlagWaitAny,
                furi_ms_to_ticks(timeout_ms));
        }

        furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);
        delivered = instance->pending_delivered;
        if(delivered) {
            *output_size = instance->pending_result_size;
            offloaded = instance->pending_result_success;
        }
        if(instance->pending_job_id == job_id) {
            // Retire: a late callback for this job_id will no longer match
            // and will leave `output`/`pending_event` alone.
            instance->pending_job_id = 0;
            instance->pending_output = NULL;
        }
        furi_event_flag_clear(instance->pending_event, COPROC_PENDING_EVENT);
        furi_mutex_release(instance->pending_mutex);
    }

    furi_mutex_release(instance->job_mutex);

    if(attempted) {
        // Round-trip timing for the link (send, module compute, result
        // back). Debug level so it costs nothing unless the log level is
        // raised; use it to compare baud rates / RX paths on hardware.
        FURI_LOG_D(
            TAG,
            "task %u: %zu B in, %s after %lu ms",
            (unsigned)task,
            input_size,
            offloaded ? "offloaded" : (delivered ? "module failed" : "timed out"),
            (unsigned long)(furi_get_tick() - start_tick)); // 1 tick = 1 ms
    }

    if(offloaded) {
        if(was_offloaded) *was_offloaded = true;
        return true;
    }

    CoprocFallbackFn fallback = instance->fallbacks[task];
    if(!fallback) return false;

    return fallback(input, input_size, output, output_size, instance->fallback_contexts[task]);
}

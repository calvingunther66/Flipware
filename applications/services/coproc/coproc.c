#include "coproc_i.h"

#include <expansion/expansion_module_present.h>
#include <lib/toolbox/crc32_calc.h>
#include <lib/toolbox/compress.h>

#define TAG "Coproc"

// Default local fallbacks, wired to Momentum's existing crc32/compress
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

static bool coproc_fallback_compress(
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    void* context) {
    UNUSED(context);

    Compress* compress =
        compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    size_t result_size = 0;
    const bool success =
        compress_encode(compress, (uint8_t*)input, input_size, output, *output_size, &result_size);
    compress_free(compress);

    if(success) *output_size = result_size;
    return success;
}

static bool coproc_fallback_decompress(
    const uint8_t* input,
    size_t input_size,
    uint8_t* output,
    size_t* output_size,
    void* context) {
    UNUSED(context);

    Compress* compress =
        compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    size_t result_size = 0;
    const bool success =
        compress_decode(compress, (uint8_t*)input, input_size, output, *output_size, &result_size);
    compress_free(compress);

    if(success) *output_size = result_size;
    return success;
}

static inline uint16_t coproc_read_u16_le(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t coproc_read_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

bool coproc_hello_decode(const uint8_t* data, size_t data_size, CoprocCapabilities* out) {
    if(!data || !out || data_size < COPROC_HELLO_MIN_SIZE) return false;
    if(data[0] < COPROC_PROTOCOL_VERSION) return false;

    out->protocol_version = data[0];
    out->fw_major = data[1];
    out->fw_minor = data[2];
    out->fw_patch = data[3];
    out->task_mask = coproc_read_u32_le(&data[4]);
    out->max_payload = coproc_read_u16_le(&data[8]);
    out->reserved = coproc_read_u16_le(&data[10]);
    out->baud_rate = data_size >= COPROC_HELLO_FULL_SIZE ? coproc_read_u32_le(&data[12]) : 0;
    return true;
}

void coproc_expansion_callback(
    void* context,
    uint16_t job_id,
    bool is_error,
    const uint8_t* data,
    size_t data_size) {
    Coproc* instance = context;

    furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);

    // job_id == 0 is reserved for the module's unsolicited capability hello
    // announcement sent after baud-rate negotiation.
    if(job_id == 0) {
        CoprocCapabilities caps;
        if(!is_error && coproc_hello_decode(data, data_size, &caps)) {
            instance->capabilities = caps;
            instance->capabilities_gen = expansion_get_connection_generation();
            FURI_LOG_I(
                TAG,
                "Module hello: fw %u.%u.%u proto v%u tasks 0x%08lx",
                caps.fw_major,
                caps.fw_minor,
                caps.fw_patch,
                caps.protocol_version,
                (unsigned long)caps.task_mask);
        }
        furi_mutex_release(instance->pending_mutex);
        return;
    }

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
            memcpy(instance->pending_output, data, copy_size);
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
    Coproc* instance = malloc(sizeof(Coproc));

    instance->job_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->next_job_id = 0;
    instance->pending_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->pending_job_id = 0;
    instance->pending_output = NULL;
    instance->pending_output_capacity = 0;
    instance->pending_result_size = 0;
    instance->pending_result_success = false;
    instance->pending_delivered = false;
    instance->pending_event = furi_event_flag_alloc();
    memset(&instance->capabilities, 0, sizeof(instance->capabilities));
    instance->capabilities_gen = 0;

    for(size_t i = 0; i < CoprocTaskCount; i++) {
        instance->fallbacks[i] = NULL;
        instance->fallback_contexts[i] = NULL;
    }

    instance->expansion = furi_record_open(RECORD_EXPANSION);
    expansion_set_coproc_callback(instance->expansion, coproc_expansion_callback, instance);

    coproc_register_fallback(instance, CoprocTaskCrc32, coproc_fallback_crc32, NULL);
    coproc_register_fallback(
        instance, CoprocTaskCompressHeatshrink, coproc_fallback_compress, NULL);
    coproc_register_fallback(
        instance, CoprocTaskDecompressHeatshrink, coproc_fallback_decompress, NULL);
    // CoprocTaskHidInject and CoprocTaskGpio act on the module's own hardware,
    // so they have no local fallback: coproc_run() returns false without one.

    furi_record_create(RECORD_COPROC, instance);
}

bool coproc_is_available(Coproc* instance) {
    furi_check(instance);
    return expansion_is_connected(instance->expansion);
}

bool coproc_get_capabilities(Coproc* instance, CoprocCapabilities* out) {
    furi_check(instance);
    furi_check(out);

    if(!expansion_is_connection_established()) return false;
    const uint32_t gen = expansion_get_connection_generation();
    if(gen == 0) return false;

    furi_mutex_acquire(instance->pending_mutex, FuriWaitForever);
    const bool valid = instance->capabilities_gen == gen;
    if(valid) {
        *out = instance->capabilities;
    }
    furi_mutex_release(instance->pending_mutex);
    return valid;
}

bool coproc_supports(Coproc* instance, CoprocTaskType task) {
    furi_check(instance);
    if(task >= CoprocTaskCount) return false;

    CoprocCapabilities caps;
    if(!coproc_get_capabilities(instance, &caps)) return false;
    return (caps.task_mask & (1UL << (uint32_t)task)) != 0;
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

    if(coproc_supports(instance, task)) {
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

        const bool sent =
            expansion_coproc_send(instance->expansion, job_id, (uint8_t)task, input, input_size);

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

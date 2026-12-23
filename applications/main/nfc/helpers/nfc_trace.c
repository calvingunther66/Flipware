#include "nfc_trace.h"

#include <furi_hal_cortex.h>
#include <stdlib.h>
#include <string.h>

#define NFC_TRACE_FLAG_IS_RESPONSE (1U << 0)
#define NFC_TRACE_FLAG_HAS_PARITY  (1U << 1)

typedef struct {
    uint32_t timestamp_fc;
    uint16_t bits;
    uint8_t flags;
    uint8_t reserved;
} NfcTraceEntryHeader;

struct NfcTrace {
    size_t head;
    size_t tail;
    size_t used;
    size_t count;
    uint32_t last_cyccnt;
    uint32_t elapsed_fc;
    bool started;
    uint8_t buf[NFC_TRACE_BUFFER_SIZE];
};

static void nfc_trace_ring_write(NfcTrace* instance, const void* src, size_t len) {
    const uint8_t* p = src;
    size_t first = NFC_TRACE_BUFFER_SIZE - instance->tail;
    if(first > len) first = len;
    memcpy(&instance->buf[instance->tail], p, first);
    if(len > first) {
        memcpy(&instance->buf[0], p + first, len - first);
    }
    instance->tail = (instance->tail + len) % NFC_TRACE_BUFFER_SIZE;
}

static void nfc_trace_ring_read(const NfcTrace* instance, size_t pos, void* dst, size_t len) {
    uint8_t* p = dst;
    size_t first = NFC_TRACE_BUFFER_SIZE - pos;
    if(first > len) first = len;
    memcpy(p, &instance->buf[pos], first);
    if(len > first) {
        memcpy(p + first, &instance->buf[0], len - first);
    }
}

NfcTrace* nfc_trace_alloc(void) {
    NfcTrace* instance = malloc(sizeof(NfcTrace));
    if(instance) {
        nfc_trace_reset(instance);
    }
    return instance;
}

void nfc_trace_free(NfcTrace* instance) {
    free(instance);
}

void nfc_trace_reset(NfcTrace* instance) {
    if(!instance) return;
    instance->head = 0;
    instance->tail = 0;
    instance->used = 0;
    instance->count = 0;
    instance->last_cyccnt = 0;
    instance->elapsed_fc = 0;
    instance->started = false;
}

void nfc_trace_append(
    NfcTrace* instance,
    uint32_t timestamp_fc,
    bool is_response,
    const uint8_t* data,
    const uint8_t* parity,
    size_t bits) {
    if(!instance || !data || bits == 0) return;

    size_t data_len = (bits + 7U) / 8U;
    if(data_len > NFC_TRACE_MAX_FRAME_BYTES) return;

    bool has_parity = (parity != NULL);
    size_t parity_len = has_parity ? ((data_len + 7U) / 8U) : 0U;
    size_t rec_size = sizeof(NfcTraceEntryHeader) + data_len + parity_len;
    if(rec_size > NFC_TRACE_BUFFER_SIZE) return;

    while((NFC_TRACE_BUFFER_SIZE - instance->used) < rec_size && instance->count > 0) {
        NfcTraceEntryHeader old_hdr;
        nfc_trace_ring_read(instance, instance->head, &old_hdr, sizeof(old_hdr));
        size_t old_data_len = ((size_t)old_hdr.bits + 7U) / 8U;
        size_t old_parity_len =
            (old_hdr.flags & NFC_TRACE_FLAG_HAS_PARITY) ? ((old_data_len + 7U) / 8U) : 0U;
        size_t old_size = sizeof(NfcTraceEntryHeader) + old_data_len + old_parity_len;
        instance->head = (instance->head + old_size) % NFC_TRACE_BUFFER_SIZE;
        instance->used -= old_size;
        instance->count--;
    }

    NfcTraceEntryHeader hdr = {
        .timestamp_fc = timestamp_fc,
        .bits = (uint16_t)bits,
        .flags = (uint8_t)((is_response ? NFC_TRACE_FLAG_IS_RESPONSE : 0U) |
                           (has_parity ? NFC_TRACE_FLAG_HAS_PARITY : 0U)),
        .reserved = 0,
    };

    nfc_trace_ring_write(instance, &hdr, sizeof(hdr));
    nfc_trace_ring_write(instance, data, data_len);
    if(has_parity) {
        nfc_trace_ring_write(instance, parity, parity_len);
    }

    instance->used += rec_size;
    instance->count++;
}

void nfc_trace_capture_callback(
    bool is_response,
    size_t bits,
    const uint8_t* data,
    const uint8_t* parity,
    void* context) {
    NfcTrace* instance = context;
    if(!instance || !data || bits == 0) return;

    uint32_t now = furi_hal_cortex_timer_get(0).start;
    if(!instance->started) {
        instance->started = true;
        instance->last_cyccnt = now;
        instance->elapsed_fc = 0;
    } else {
        uint32_t delta = now - instance->last_cyccnt;
        instance->last_cyccnt = now;
        uint32_t ins_per_us = furi_hal_cortex_instructions_per_microsecond();
        instance->elapsed_fc +=
            (uint32_t)(((uint64_t)delta * 1356ULL) / ((uint64_t)ins_per_us * 100ULL));
    }

    nfc_trace_append(instance, instance->elapsed_fc, is_response, data, parity, bits);
}

size_t nfc_trace_read_entries(NfcTrace* instance, NfcTraceReadCallback callback, void* context) {
    if(!instance || !callback) return 0;

    uint8_t frame[NFC_TRACE_MAX_FRAME_BYTES];
    uint8_t parity[(NFC_TRACE_MAX_FRAME_BYTES + 7U) / 8U];
    size_t pos = instance->head;
    size_t visited = 0;

    for(size_t i = 0; i < instance->count; i++) {
        NfcTraceEntryHeader hdr;
        nfc_trace_ring_read(instance, pos, &hdr, sizeof(hdr));
        pos = (pos + sizeof(hdr)) % NFC_TRACE_BUFFER_SIZE;

        size_t data_len = ((size_t)hdr.bits + 7U) / 8U;
        bool has_parity = (hdr.flags & NFC_TRACE_FLAG_HAS_PARITY) != 0;
        size_t parity_len = has_parity ? ((data_len + 7U) / 8U) : 0U;

        nfc_trace_ring_read(instance, pos, frame, data_len);
        pos = (pos + data_len) % NFC_TRACE_BUFFER_SIZE;

        if(has_parity) {
            nfc_trace_ring_read(instance, pos, parity, parity_len);
            pos = (pos + parity_len) % NFC_TRACE_BUFFER_SIZE;
        }

        bool is_response = (hdr.flags & NFC_TRACE_FLAG_IS_RESPONSE) != 0;
        visited++;
        if(!callback(
               hdr.timestamp_fc,
               is_response,
               hdr.bits,
               frame,
               has_parity ? parity : NULL,
               context)) {
            break;
        }
    }

    nfc_trace_reset(instance);
    return visited;
}

size_t nfc_trace_count(const NfcTrace* instance) {
    return instance ? instance->count : 0;
}

#pragma once

#include "coproc.h"

#include <furi.h>
#include <expansion/expansion.h>

#define COPROC_PENDING_EVENT (1UL << 0)

struct Coproc {
    Expansion* expansion;

    CoprocFallbackFn fallbacks[CoprocTaskCount];
    void* fallback_contexts[CoprocTaskCount];

    // Serializes coproc_run() callers against each other and against the
    // link's actual one-job-at-a-time capacity. Held for the whole duration
    // of a coproc_run() call (offload attempt + fallback), but NOT held
    // across the wait for coproc_expansion_callback() - see pending_mutex.
    FuriMutex* job_mutex;
    uint16_t next_job_id; // only touched while job_mutex is held

    // Guards the fields below, which coproc_expansion_callback() (running on
    // an expansion-service thread) and callers (running on arbitrary threads)
    // both touch. Never held across a blocking wait, on either side, to avoid
    // a submit-then-wait / deliver deadlock.
    FuriMutex* pending_mutex;
    uint16_t pending_job_id; // 0 == no job currently pending
    uint8_t* pending_output; // caller's buffer; NULL once retired
    size_t pending_output_capacity;
    size_t pending_result_size;
    bool pending_result_success;
    bool pending_delivered;
    // Single reusable event flag owned by Coproc and gated by pending_job_id,
    // so timeouts never allocate or leak memory.
    FuriEventFlag* pending_event;

    // Negotiated module capabilities from COPROC_TASK_HELLO, valid only while
    // capabilities_gen != 0 and matches expansion_get_connection_generation().
    CoprocCapabilities capabilities;
    uint32_t capabilities_gen;
};

// Decode a COPROC_TASK_HELLO wire payload into `out`.
bool coproc_hello_decode(const uint8_t* data, size_t data_size, CoprocCapabilities* out);

// Copy the active connection's negotiated capabilities into `out`.
// Returns false if no module is connected or no valid hello was received.
bool coproc_get_capabilities(Coproc* instance, CoprocCapabilities* out);

// Called on an expansion-service thread when a job result (or job_id == 0
// capability hello) is fully reassembled. Matches against pending_job_id; a
// result for a job that coproc_run() has already abandoned (timeout) is
// silently dropped without touching pending_output or pending_event.
void coproc_expansion_callback(
    void* context,
    uint16_t job_id,
    bool is_error,
    const uint8_t* data,
    size_t data_size);

/**
 * @file expansion_coproc.h
 * @brief The Coproc channel between the expansion and coproc services.
 *
 * Firmware-internal: not part of the app SDK. Apps use coproc.h.
 */
#pragma once

#include "expansion.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The biggest message (a job, a result or an event), in bytes. */
#define EXPANSION_WORKER_COPROC_MAX_MESSAGE_SIZE (4096U)

typedef struct {
    uint16_t job_id;
    uint8_t task_type;
    bool is_event; /**< Sent by the module of its own accord, not the result of a job. */
    bool is_error;
    const uint8_t* data; /**< Only valid during the call. */
    size_t data_size;
} ExpansionCoprocMessage;

/**
 * Bit N set: events of task N are wanted. The worker refuses the others at
 * their first chunk, and the module then stops sending them.
 */
extern volatile uint32_t expansion_coproc_event_mask;

/**
 * @brief Take a complete message from the module.
 *
 * Implemented by the coproc service. Runs on the worker's thread: keep it
 * fast and don't call into expansion.h.
 */
void coproc_handle_message(const ExpansionCoprocMessage* message);

/**
 * @brief Like expansion_coproc_send(), with up to `window` chunks unconfirmed.
 */
bool expansion_coproc_send_windowed(
    Expansion* instance,
    uint16_t job_id,
    uint8_t task_type,
    const uint8_t* data,
    size_t data_size,
    uint8_t window);

/** Hands a message to the coproc service and to an app's own callback. */
void expansion_coproc_dispatch(const ExpansionCoprocMessage* message);

#ifdef __cplusplus
}
#endif

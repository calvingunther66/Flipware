#include "expansion_worker.h"

#include <power/power_service/power.h>
#include <furi_hal_power.h>

#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>

#include <furi.h>
#include <rpc/rpc.h>

#include "expansion_protocol.h"
#include "expansion_coproc.h"
#include "expansion_module_present.h"

#define TAG "ExpansionSrv"

static volatile uint32_t expansion_connection_baud_rate = 0;
// Bumped here on the worker thread at the handshake, before the module can
// send its capability hello on the same thread. Bumping it later on the
// control thread let a fast hello be stamped with the old generation, and
// coproc then never saw matching capabilities (offload stayed off).
static volatile uint32_t expansion_connection_generation = 0;

uint32_t expansion_get_connection_baud_rate(void) {
    return expansion_connection_baud_rate;
}

uint32_t expansion_get_connection_generation(void) {
    return expansion_connection_generation;
}

// Was 768 bytes, sized for the original shallow call depth (frame
// decode/encode only). Servicing outbound coprocessor sends now happens on
// this same thread (expansion_worker_service_coproc_tx ->
// expansion_worker_send_frame -> expansion_protocol_encode), nested inside the existing receive-callback
// chain - a real stack watermark warning (248 bytes free) was observed at
// 768, immediately followed by the worker repeatedly restarting. Bumped
// with real headroom rather than the minimum that clears the warning.
#define EXPANSION_WORKER_STACK_SZIE (2048UL)
// RX staging buffer between the UART DMA callback (IRQ) and the worker
// thread. It used to hold exactly one encoded frame, so any burst bigger than
// one frame (e.g. a STATUS ack immediately followed by the next DATA/COPROC
// frame) was silently dropped by the zero-timeout send from IRQ context. Sized
// to several frames so the worker can lag a little at high baud rates, which
// is also a prerequisite for ever pipelining coproc chunks.
#define EXPANSION_WORKER_BUFFER_SIZE \
    (8UL * (sizeof(ExpansionFrame) + sizeof(ExpansionFrameChecksum)))
// Bytes copied out of the HAL DMA ring per step inside the IRQ callback. Kept
// small because it lives on the interrupt stack.
#define EXPANSION_WORKER_DMA_CHUNK_SIZE (32UL)

/**
 * @brief Coproc chunks that the module may send before we have confirmed them.
 *
 * Told to the module in every job request. All that the module may send on its
 * own has to fit the UART's DMA ring: these chunks, a status for each chunk of
 * ours, and a heartbeat. Then nothing is lost however late the ring's interrupt
 * comes, and a flash erase holds it up for longer than the ring takes to fill.
 */
#define EXPANSION_WORKER_COPROC_RX_WINDOW (3U)

// Chunks that we send before the module has confirmed them, at most
#define EXPANSION_WORKER_COPROC_TX_WINDOW_MAX (8U)

#define EXPANSION_WORKER_FRAME_SIZE(content) \
    (sizeof(ExpansionFrameHeader) + (content) + sizeof(ExpansionFrameChecksum))
static_assert(
    EXPANSION_WORKER_COPROC_RX_WINDOW * EXPANSION_WORKER_FRAME_SIZE(sizeof(ExpansionFrameCoproc)) +
            EXPANSION_WORKER_COPROC_TX_WINDOW_MAX *
                EXPANSION_WORKER_FRAME_SIZE(sizeof(ExpansionFrameStatus)) +
            EXPANSION_WORKER_FRAME_SIZE(0) <
        FURI_HAL_SERIAL_DMA_BUFFER_SIZE,
    "The module can send more than the DMA ring holds");

// How long the worker keeps its higher priority after the last job or event
#define EXPANSION_WORKER_COPROC_PRIORITY_MS (5000UL)

volatile uint32_t expansion_coproc_event_mask = 0;

// Chunks that a message of this size takes; an empty one still takes one.
static uint16_t expansion_worker_coproc_chunks(size_t data_size) {
    return data_size ? (data_size + EXPANSION_PROTOCOL_COPROC_MAX_PAYLOAD_SIZE - 1) /
                           EXPANSION_PROTOCOL_COPROC_MAX_PAYLOAD_SIZE :
                       1;
}

typedef enum {
    ExpansionWorkerStateHandShake,
    ExpansionWorkerStateConnected,
    ExpansionWorkerStateRpcActive,
} ExpansionWorkerState;

typedef enum {
    ExpansionWorkerExitReasonUnknown,
    ExpansionWorkerExitReasonUser,
    ExpansionWorkerExitReasonError,
    ExpansionWorkerExitReasonTimeout,
} ExpansionWorkerExitReason;

typedef enum {
    ExpansionWorkerFlagStop = 1 << 0,
    ExpansionWorkerFlagData = 1 << 1,
    ExpansionWorkerFlagError = 1 << 2,
    ExpansionWorkerFlagCoprocTx = 1 << 3,
} ExpansionWorkerFlag;

#define EXPANSION_ALL_FLAGS                                                         \
    (ExpansionWorkerFlagData | ExpansionWorkerFlagStop | ExpansionWorkerFlagError | \
     ExpansionWorkerFlagCoprocTx)

// ExpansionCoprocTxRequest is defined in expansion_worker.h. Outbound
// coprocessor job requests are always executed by the worker's own thread -
// never touch tx_semaphore or the UART handle from any other thread.
struct ExpansionWorker {
    FuriThread* thread;
    FuriStreamBuffer* rx_buf;
    FuriMutex* tx_mutex;

    // Leaf mutex synchronizing coproc_tx_closed, coproc_tx_active, and
    // coproc_tx_queue between the worker thread, ExpansionSrv enqueue/cancel,
    // and teardown. Never held while acquiring tx_semaphore/tx_mutex or
    // performing UART I/O.
    FuriMutex* coproc_tx_mutex;

    // Single-slot handoff for outbound coprocessor job requests; capacity 1
    // is sufficient because callers are already serialized one-job-at-a-time
    // by coproc_run()'s own mutex. Only ever drained by the worker thread
    // (or cancelled on caller timeout under coproc_tx_mutex).
    FuriMessageQueue* coproc_tx_queue;

    // Shared outbound ack gate: the link permits only one un-acked chunked
    // send in flight at a time, regardless of whether it belongs to the RPC
    // (Data frame) or coprocessor (Coproc frame) channel. Allocated once the
    // handshake completes (entering Connected state), freed on worker exit -
    // its lifetime is NOT tied to the RPC session, since Coproc sends are
    // valid whether or not RPC is active.
    FuriSemaphore* tx_semaphore;

    // Outbound coproc send state. Chunks go out in bursts of up to the
    // request's window: the worker acquires tx_semaphore, sends a burst, and
    // releases the semaphore when the module has confirmed all of it. RPC gets
    // its turn between bursts, and since a Data frame and a coproc chunk are
    // never unconfirmed at the same time, every status is clearly for the one
    // or the other.
    //
    // A burst is started and continued from the worker's receive loop, never
    // by blocking on tx_semaphore there: this is the only thread that can
    // process the status that releases it. If RPC holds the semaphore the
    // burst is tried again on the next status, which must be the one for RPC's
    // frame.
    ExpansionCoprocTxRequest* coproc_tx_active; // NULL when idle
    // Set by the worker thread once it stops servicing coproc sends.
    volatile bool coproc_tx_closed;
    uint16_t coproc_tx_chunk_next;
    // Worker thread only: chunks sent and not yet confirmed, whether one was
    // refused, and whose they are (the sender may give up meanwhile).
    uint8_t coproc_tx_unconfirmed;
    bool coproc_tx_refused;
    ExpansionCoprocTxRequest* coproc_tx_burst_req;

    FuriHalSerialId serial_id;
    FuriHalSerialHandle* serial_handle;

    RpcSession* rpc_session;

    // Inbound coprocessor message (a job's result, or an event) that is being
    // put together. The buffer exists only while one is, not for as long as a
    // module is attached (the VGM stays attached all day), and is only as big
    // as the message says it needs.
    uint16_t coproc_rx_job_id;
    uint16_t coproc_rx_chunk_next;
    size_t coproc_rx_len;
    size_t coproc_rx_size;
    uint8_t* coproc_rx_buf;

    // See expansion_worker_update_priority()
    uint32_t coproc_last_tick;
    bool coproc_priority;

    ExpansionWorkerState state;
    ExpansionWorkerExitReason exit_reason;
    ExpansionWorkerCallback callback;
    void* cb_context;

    // Diagnostic only: last UART RX error event bitmask, set from IRQ
    // context and logged from the worker thread (logging directly from IRQ
    // context is avoided).
    volatile FuriHalSerialRxEvent last_rx_error_event;
};

// Called in IRQ context (USART IDLE/error interrupt or DMA half/full-transfer
// interrupt). RX runs through the HAL's circular DMA ring rather than one
// interrupt per byte: at 1.8 Mbaud the per-byte path fired ~180k IRQs/s, each
// doing a FreeRTOS stream-buffer send, and any IRQ latency longer than the
// 8-byte hardware FIFO (~43 us at 1.8 Mbaud) overran the USART.
static void expansion_worker_serial_rx_dma_callback(
    FuriHalSerialHandle* handle,
    FuriHalSerialRxEvent event,
    size_t size,
    void* context) {
    furi_assert(handle);
    furi_assert(context);

    ExpansionWorker* instance = context;

    if(event & (FuriHalSerialRxEventNoiseError | FuriHalSerialRxEventFrameError |
                FuriHalSerialRxEventOverrunError)) {
        instance->last_rx_error_event = event;
        furi_thread_flags_set(furi_thread_get_id(instance->thread), ExpansionWorkerFlagError);
    } else if(event & (FuriHalSerialRxEventData | FuriHalSerialRxEventIdle)) {
        uint8_t chunk[EXPANSION_WORKER_DMA_CHUNK_SIZE];
        bool pushed = false;
        bool dropped = false;

        while(size) {
            const size_t got =
                furi_hal_serial_dma_rx(handle, chunk, size > sizeof(chunk) ? sizeof(chunk) : size);
            if(got == 0) break;
            size -= got;
            const size_t sent = furi_stream_buffer_send(instance->rx_buf, chunk, got, 0);
            if(sent) pushed = true;
            if(sent != got) dropped = true;
        }

        if(dropped) {
            // Losing bytes desynchronises framing; reset the link explicitly
            // instead of letting a corrupted frame surface later as a
            // checksum error or a timeout.
            furi_thread_flags_set(furi_thread_get_id(instance->thread), ExpansionWorkerFlagError);
        } else if(pushed) {
            furi_thread_flags_set(furi_thread_get_id(instance->thread), ExpansionWorkerFlagData);
        }
    }
}

static bool expansion_worker_send_frame(ExpansionWorker* instance, const ExpansionFrame* frame);

// Ends the active coproc send, if it still is `req`, and wakes its caller.
static void expansion_worker_finish_coproc_tx(
    ExpansionWorker* instance,
    ExpansionCoprocTxRequest* req,
    bool success) {
    furi_mutex_acquire(instance->coproc_tx_mutex, FuriWaitForever);
    if(req && instance->coproc_tx_active == req) {
        instance->coproc_tx_active = NULL;
        req->success = success;
        furi_semaphore_release(req->done);
    }
    furi_mutex_release(instance->coproc_tx_mutex);
}

// The worker has a low priority, so that a busy app loses frames of the mirrored
// screen and not its speed. But then an app that is busy for as long as
// EXPANSION_PROTOCOL_TIMEOUT_MS also loses the link, and one that works with the
// module needs it. So while there are jobs and events, the worker has the priority
// of an app, and with that its share of the time.
// Only ever called from the worker's own thread.
static void expansion_worker_update_priority(ExpansionWorker* instance, bool coproc) {
    if(coproc) {
        instance->coproc_last_tick = furi_get_tick();
    } else if(
        furi_get_tick() - instance->coproc_last_tick <
        furi_ms_to_ticks(EXPANSION_WORKER_COPROC_PRIORITY_MS)) {
        return;
    }
    if(coproc == instance->coproc_priority) return;
    instance->coproc_priority = coproc;
    furi_thread_set_current_priority(coproc ? FuriThreadPriorityNormal : FuriThreadPriorityLow);
}

// Copies the active send's next chunk into `frame` and its window into
// `window`: once this returns, the caller may give up at any time and take the
// request away. Takes the next queued send if there is no active one. Returns
// the send that the chunk belongs to, only to compare it, or NULL if there is
// nothing (more) to send.
static ExpansionCoprocTxRequest* expansion_worker_coproc_next_chunk(
    ExpansionWorker* instance,
    ExpansionFrame* frame,
    uint8_t* window) {
    furi_mutex_acquire(instance->coproc_tx_mutex, FuriWaitForever);
    if(!instance->coproc_tx_active && !instance->coproc_tx_unconfirmed &&
       furi_message_queue_get(instance->coproc_tx_queue, &instance->coproc_tx_active, 0) ==
           FuriStatusOk) {
        instance->coproc_tx_chunk_next = 0;
    }

    ExpansionCoprocTxRequest* req = instance->coproc_tx_active;
    const uint16_t seq = instance->coproc_tx_chunk_next;
    const uint16_t total = req ? expansion_worker_coproc_chunks(req->data_size) : 0;
    if(seq >= total) {
        req = NULL;
    } else {
        const size_t offset = (size_t)seq * EXPANSION_PROTOCOL_COPROC_MAX_PAYLOAD_SIZE;
        ExpansionFrameCoproc* chunk = &frame->content.coproc;
        frame->header.type = ExpansionFrameTypeCoproc;
        chunk->job_id = req->job_id;
        chunk->task_type = req->task_type;
        chunk->flags =
            ExpansionFrameCoprocFlagRequest | (seq == 0 ? ExpansionFrameCoprocFlagFirst : 0) |
            (seq + 1 == total ? ExpansionFrameCoprocFlagLast : 0) |
            (EXPANSION_WORKER_COPROC_RX_WINDOW << EXPANSION_PROTOCOL_COPROC_WINDOW_SHIFT);
        chunk->chunk_seq = seq;
        chunk->chunk_total = total;
        chunk->payload_len =
            MIN(req->data_size - offset, (size_t)EXPANSION_PROTOCOL_COPROC_MAX_PAYLOAD_SIZE);
        memcpy(chunk->payload, req->data + offset, chunk->payload_len);
        instance->coproc_tx_chunk_next = seq + 1;
        *window = req->window;
    }
    furi_mutex_release(instance->coproc_tx_mutex);
    return req;
}

// Sends the next burst, if there is something to send and no frame of ours is
// waiting for its status. Only ever called from the worker's own thread.
// tx_held: the caller holds tx_semaphore and hands it over.
static void expansion_worker_service_coproc_tx(ExpansionWorker* instance, bool tx_held) {
    if(!tx_held && (instance->coproc_tx_unconfirmed ||
                    furi_semaphore_acquire(instance->tx_semaphore, 0) != FuriStatusOk)) {
        return;
    }

    ExpansionFrame frame;
    ExpansionCoprocTxRequest* req;
    uint8_t window = 0;
    instance->coproc_tx_burst_req = NULL;
    instance->coproc_tx_refused = false;
    while((req = expansion_worker_coproc_next_chunk(instance, &frame, &window))) {
        instance->coproc_tx_burst_req = req;
        expansion_worker_update_priority(instance, true);
        if(!expansion_worker_send_frame(instance, &frame)) {
            expansion_worker_finish_coproc_tx(instance, req, false);
            break;
        }
        if(++instance->coproc_tx_unconfirmed >=
           MIN(window, EXPANSION_WORKER_COPROC_TX_WINDOW_MAX)) {
            break;
        }
    }

    if(!instance->coproc_tx_unconfirmed) furi_semaphore_release(instance->tx_semaphore);
}

// Every status comes through here. Returns false if the link has to go down.
static bool expansion_worker_handle_status(ExpansionWorker* instance, uint8_t error) {
    // After RPC's frame a waiting burst goes first, without letting go of the
    // semaphore: RPC's thread would take it before this one gets to run again,
    // and a steady screen stream would keep coproc out. After a burst it is
    // RPC's turn.
    const bool was_rpc = !instance->coproc_tx_unconfirmed;
    if(was_rpc) {
        if(error != ExpansionFrameErrorNone) return false;
    } else {
        // For a coproc chunk. A refused one ends its message, not the link.
        if(error != ExpansionFrameErrorNone) instance->coproc_tx_refused = true;
        if(--instance->coproc_tx_unconfirmed) return true;

        ExpansionCoprocTxRequest* req = instance->coproc_tx_burst_req;
        furi_mutex_acquire(instance->coproc_tx_mutex, FuriWaitForever);
        const bool complete = instance->coproc_tx_active == req &&
                              instance->coproc_tx_chunk_next >=
                                  expansion_worker_coproc_chunks(req->data_size);
        furi_mutex_release(instance->coproc_tx_mutex);
        if(complete || instance->coproc_tx_refused) {
            expansion_worker_finish_coproc_tx(instance, req, !instance->coproc_tx_refused);
        }
        furi_semaphore_release(instance->tx_semaphore);
        // If RPC's thread waits for that, let it: it may have the same priority
        furi_thread_yield();
    }
    expansion_worker_service_coproc_tx(instance, was_rpc);
    return true;
}

static size_t expansion_worker_receive_callback(uint8_t* data, size_t data_size, void* context) {
    ExpansionWorker* instance = context;

    size_t received_size = 0;

    while(true) {
        received_size += furi_stream_buffer_receive(
            instance->rx_buf, data + received_size, data_size - received_size, 0);

        if(received_size == data_size) break;

        const uint32_t flags = furi_thread_flags_wait(
            EXPANSION_ALL_FLAGS, FuriFlagWaitAny, furi_ms_to_ticks(EXPANSION_PROTOCOL_TIMEOUT_MS));

        // Serviced unconditionally, not as an `else if` branch below: Data is
        // set on every heartbeat/byte burst, so on a live link it is almost
        // always set alongside CoprocTx, and an `else if` chain would starve
        // CoprocTx of ever being handled - the caller would then block for
        // its full timeout budget on every single job. Guard on the error
        // path explicitly rather than masking out FuriFlagError: the error
        // return is a whole encoded value (e.g. FuriFlagErrorTimeout =
        // 0xFFFFFFFE), not a flag-bit union, and happens to have bit 3 set -
        // the same bit as ExpansionWorkerFlagCoprocTx - so a bitmask
        // approach would spuriously fire this on every plain timeout tick.
        if(!(flags & FuriFlagError) && (flags & ExpansionWorkerFlagCoprocTx) &&
           instance->tx_semaphore) {
            expansion_worker_service_coproc_tx(instance, false);
        }

        if(flags & FuriFlagError) {
            if(flags == (unsigned)FuriFlagErrorTimeout) {
                // Exiting due to timeout
                instance->exit_reason = ExpansionWorkerExitReasonTimeout;
            } else {
                // Exiting due to an unspecified error
                FURI_LOG_E(TAG, "furi_thread_flags_wait failed, flags=0x%08lx", flags);
                instance->exit_reason = ExpansionWorkerExitReasonError;
            }
            break;
        } else if(flags & ExpansionWorkerFlagStop) {
            // Exiting due to explicit request
            instance->exit_reason = ExpansionWorkerExitReasonUser;
            break;
        } else if(flags & ExpansionWorkerFlagError) {
            // Exiting due to a UART RX error (noise/framing/overrun) or a
            // staging-buffer overflow - see
            // expansion_worker_serial_rx_dma_callback().
            if(instance->last_rx_error_event) {
                FURI_LOG_E(TAG, "UART RX error, event=0x%08x", instance->last_rx_error_event);
            } else {
                FURI_LOG_E(TAG, "UART RX staging buffer overflow, bytes dropped");
            }
            instance->exit_reason = ExpansionWorkerExitReasonError;
            break;
        } else if(flags & ExpansionWorkerFlagData) {
            // Go to buffer reading
            continue;
        } else if(flags & ExpansionWorkerFlagCoprocTx) {
            // Already serviced above; nothing left to do but loop back
            // and re-check the stream buffer / wait again.
            continue;
        }
    }

    return received_size;
}

static inline bool
    expansion_worker_receive_frame(ExpansionWorker* instance, ExpansionFrame* frame) {
    return expansion_protocol_decode(frame, expansion_worker_receive_callback, instance) ==
           ExpansionProtocolStatusOk;
}

static size_t
    expansion_worker_send_callback(const uint8_t* data, size_t data_size, void* context) {
    ExpansionWorker* instance = context;
    return furi_hal_serial_dma_tx(instance->serial_handle, data, data_size, false) ? data_size : 0;
}

static bool expansion_worker_send_frame(ExpansionWorker* instance, const ExpansionFrame* frame) {
    // RPC sends from its session's own thread (see
    // expansion_worker_rpc_send_callback), the rest comes from the worker's
    // thread: keep the frames of the two from interleaving on the wire.
    furi_mutex_acquire(instance->tx_mutex, FuriWaitForever);
    const bool success =
        expansion_protocol_encode(frame, expansion_worker_send_callback, instance) ==
        ExpansionProtocolStatusOk;
    furi_mutex_release(instance->tx_mutex);
    return success;
}

static bool expansion_worker_send_heartbeat(ExpansionWorker* instance) {
    const ExpansionFrame frame = {
        .header.type = ExpansionFrameTypeHeartbeat,
        .content.heartbeat = {},
    };

    return expansion_worker_send_frame(instance, &frame);
}

static bool
    expansion_worker_send_status_response(ExpansionWorker* instance, ExpansionFrameError error) {
    const ExpansionFrame frame = {
        .header.type = ExpansionFrameTypeStatus,
        .content.status.error = error,
    };

    return expansion_worker_send_frame(instance, &frame);
}

static bool expansion_worker_send_data_response(
    ExpansionWorker* instance,
    const uint8_t* data,
    size_t data_size) {
    furi_assert(data_size <= EXPANSION_PROTOCOL_MAX_DATA_SIZE);

    ExpansionFrame frame = {
        .header.type = ExpansionFrameTypeData,
        .content.data.size = data_size,
    };

    memcpy(frame.content.data.bytes, data, data_size);
    return expansion_worker_send_frame(instance, &frame);
}

// Called in Rpc session thread context
static void expansion_worker_rpc_send_callback(void* context, uint8_t* data, size_t data_size) {
    ExpansionWorker* instance = context;

    for(size_t sent_data_size = 0; sent_data_size < data_size;) {
        if(furi_semaphore_acquire(
               instance->tx_semaphore, furi_ms_to_ticks(EXPANSION_PROTOCOL_TIMEOUT_MS)) !=
           FuriStatusOk) {
            furi_thread_flags_set(furi_thread_get_id(instance->thread), ExpansionWorkerFlagError);
            break;
        }

        const size_t current_data_size =
            MIN(data_size - sent_data_size, EXPANSION_PROTOCOL_MAX_DATA_SIZE);
        if(!expansion_worker_send_data_response(
               instance, data + sent_data_size, current_data_size)) {
            // Stock code used to `break` here without releasing tx_semaphore,
            // which it had already acquired above - a failed send here
            // permanently leaked one count off a binary (max-1) semaphore
            // shared with the Coproc channel, silently starving every future
            // Coproc send while RPC itself kept working (its own next
            // acquire is satisfied by the next inbound Status release, so
            // the leak was invisible from the RPC side). Release before
            // breaking so a single failed chunk send doesn't permanently
            // wedge the shared gate.
            furi_semaphore_release(instance->tx_semaphore);
            break;
        }
        sent_data_size += current_data_size;
    }
}

static bool expansion_worker_rpc_session_open(ExpansionWorker* instance) {
    Rpc* rpc = furi_record_open(RECORD_RPC);
    instance->rpc_session = rpc_session_open(rpc, RpcOwnerUart);

    if(instance->rpc_session) {
        rpc_session_set_context(instance->rpc_session, instance);
        rpc_session_set_send_bytes_callback(
            instance->rpc_session, expansion_worker_rpc_send_callback);
    }

    return instance->rpc_session != NULL;
}

static void expansion_worker_rpc_session_close(ExpansionWorker* instance) {
    if(instance->rpc_session) {
        rpc_session_close(instance->rpc_session);
    }

    furi_record_close(RECORD_RPC);
}

static bool expansion_worker_handle_state_handshake(
    ExpansionWorker* instance,
    const ExpansionFrame* rx_frame) {
    bool success = false;

    do {
        if(rx_frame->header.type != ExpansionFrameTypeBaudRate) break;
        const uint32_t baud_rate = rx_frame->content.baud_rate.baud;

        FURI_LOG_D(TAG, "Proposed baud rate: %lu", baud_rate);

        if(furi_hal_serial_is_baud_rate_supported(instance->serial_handle, baud_rate)) {
            instance->state = ExpansionWorkerStateConnected;
            instance->tx_semaphore = furi_semaphore_alloc(1, 1);
            expansion_connection_baud_rate = baud_rate;
            uint32_t next_gen = expansion_connection_generation + 1;
            if(next_gen == 0) next_gen = 1;
            expansion_connection_generation = next_gen;
            instance->callback(instance->cb_context, ExpansionWorkerCallbackReasonConnected);
            // Send response at previous baud rate
            if(!expansion_worker_send_status_response(instance, ExpansionFrameErrorNone)) break;
            furi_hal_serial_set_br(instance->serial_handle, baud_rate);

        } else {
            if(!expansion_worker_send_status_response(instance, ExpansionFrameErrorBaudRate))
                break;
            FURI_LOG_E(TAG, "Bad baud rate");
        }
        success = true;
    } while(false);

    return success;
}

static void expansion_worker_coproc_rx_release(ExpansionWorker* instance) {
    free(instance->coproc_rx_buf);
    instance->coproc_rx_buf = NULL;
}

// Starts a message. Returns false to refuse it: nobody wants the event, or it
// is too big, or RAM is short (a job's caller then computes the result itself).
static bool
    expansion_worker_coproc_rx_begin(ExpansionWorker* instance, const ExpansionFrameCoproc* chunk) {
    expansion_worker_coproc_rx_release(instance);
    instance->coproc_rx_job_id = chunk->job_id;
    instance->coproc_rx_chunk_next = 0;
    instance->coproc_rx_len = 0;
    instance->coproc_rx_size =
        (size_t)chunk->chunk_total * EXPANSION_PROTOCOL_COPROC_MAX_PAYLOAD_SIZE;

    if((chunk->flags & ExpansionFrameCoprocFlagRequest) &&
       (chunk->task_type >= 32 || !(expansion_coproc_event_mask & (1UL << chunk->task_type)))) {
        return false;
    }
    if(!chunk->chunk_total ||
       chunk->chunk_total >
           expansion_worker_coproc_chunks(EXPANSION_WORKER_COPROC_MAX_MESSAGE_SIZE) ||
       memmgr_heap_get_max_free_block() < instance->coproc_rx_size + 512) {
        return false;
    }
    instance->coproc_rx_buf = malloc(instance->coproc_rx_size);
    return true;
}

// Takes a chunk of an inbound message and hands the message on once it is
// complete. Always answers with a status: a message that isn't wanted, is out
// of order or doesn't fit is refused, which doesn't take the link down.
static bool expansion_worker_handle_coproc_frame(
    ExpansionWorker* instance,
    const ExpansionFrame* rx_frame) {
    const ExpansionFrameCoproc* chunk = &rx_frame->content.coproc;
    bool ok = !(chunk->flags & ExpansionFrameCoprocFlagFirst) ||
              expansion_worker_coproc_rx_begin(instance, chunk);

    ok = ok && instance->coproc_rx_buf && chunk->job_id == instance->coproc_rx_job_id &&
         chunk->chunk_seq == instance->coproc_rx_chunk_next &&
         chunk->payload_len <= instance->coproc_rx_size - instance->coproc_rx_len;
    if(ok) {
        memcpy(
            instance->coproc_rx_buf + instance->coproc_rx_len, chunk->payload, chunk->payload_len);
        instance->coproc_rx_len += chunk->payload_len;
        instance->coproc_rx_chunk_next++;
    }

    if(ok && (chunk->flags & ExpansionFrameCoprocFlagLast)) {
        expansion_coproc_dispatch(&(const ExpansionCoprocMessage){
            .job_id = chunk->job_id,
            .task_type = chunk->task_type,
            .is_event = (chunk->flags & ExpansionFrameCoprocFlagRequest) != 0,
            .is_error = (chunk->flags & ExpansionFrameCoprocFlagError) != 0,
            .data = instance->coproc_rx_buf,
            .data_size = instance->coproc_rx_len,
        });
        expansion_worker_coproc_rx_release(instance);
    } else if(!ok) {
        expansion_worker_coproc_rx_release(instance);
    }

    return expansion_worker_send_status_response(
        instance, ok ? ExpansionFrameErrorNone : ExpansionFrameErrorUnknown);
}

static bool expansion_worker_handle_state_connected(
    ExpansionWorker* instance,
    const ExpansionFrame* rx_frame) {
    bool success = false;

    do {
        if(rx_frame->header.type == ExpansionFrameTypeControl) {
            const uint8_t command = rx_frame->content.control.command;
            if(command == ExpansionFrameControlCommandStartRpc) {
                if(!expansion_worker_rpc_session_open(instance)) break;
                instance->state = ExpansionWorkerStateRpcActive;
            } else if(command == ExpansionFrameControlCommandEnableOtg) {
                Power* power = furi_record_open(RECORD_POWER);
                power_enable_otg(power, true);
                furi_record_close(RECORD_POWER);
            } else if(command == ExpansionFrameControlCommandDisableOtg) {
                Power* power = furi_record_open(RECORD_POWER);
                power_enable_otg(power, false);
                furi_record_close(RECORD_POWER);
            } else {
                break;
            }

            if(!expansion_worker_send_status_response(instance, ExpansionFrameErrorNone)) break;

        } else if(rx_frame->header.type == ExpansionFrameTypeHeartbeat) {
            if(!expansion_worker_send_heartbeat(instance)) break;

        } else if(rx_frame->header.type == ExpansionFrameTypeCoproc) {
            if(!expansion_worker_handle_coproc_frame(instance, rx_frame)) break;

        } else if(rx_frame->header.type == ExpansionFrameTypeStatus) {
            if(!expansion_worker_handle_status(instance, rx_frame->content.status.error)) break;

        } else {
            break;
        }
        success = true;
    } while(false);

    return success;
}

static bool expansion_worker_handle_state_rpc_active(
    ExpansionWorker* instance,
    const ExpansionFrame* rx_frame) {
    bool success = false;

    do {
        if(rx_frame->header.type == ExpansionFrameTypeData) {
            if(!expansion_worker_send_status_response(instance, ExpansionFrameErrorNone)) break;

            const size_t size_consumed = rpc_session_feed(
                instance->rpc_session,
                rx_frame->content.data.bytes,
                rx_frame->content.data.size,
                EXPANSION_PROTOCOL_TIMEOUT_MS);
            if(size_consumed != rx_frame->content.data.size) {
                FURI_LOG_E(
                    TAG,
                    "rpc_session_feed short: consumed %zu of %u",
                    size_consumed,
                    rx_frame->content.data.size);
                break;
            }

        } else if(rx_frame->header.type == ExpansionFrameTypeControl) {
            const uint8_t command = rx_frame->content.control.command;
            if(command == ExpansionFrameControlCommandStopRpc) {
                instance->state = ExpansionWorkerStateConnected;
                expansion_worker_rpc_session_close(instance);
            } else {
                break;
            }

            if(!expansion_worker_send_status_response(instance, ExpansionFrameErrorNone)) break;

        } else if(rx_frame->header.type == ExpansionFrameTypeStatus) {
            if(!expansion_worker_handle_status(instance, rx_frame->content.status.error)) break;

        } else if(rx_frame->header.type == ExpansionFrameTypeHeartbeat) {
            if(!expansion_worker_send_heartbeat(instance)) break;

        } else if(rx_frame->header.type == ExpansionFrameTypeCoproc) {
            if(!expansion_worker_handle_coproc_frame(instance, rx_frame)) break;

        } else {
            break;
        }
        success = true;
    } while(false);

    return success;
}

typedef bool (*ExpansionWorkerStateHandler)(ExpansionWorker*, const ExpansionFrame*);

static const ExpansionWorkerStateHandler expansion_handlers[] = {
    [ExpansionWorkerStateHandShake] = expansion_worker_handle_state_handshake,
    [ExpansionWorkerStateConnected] = expansion_worker_handle_state_connected,
    [ExpansionWorkerStateRpcActive] = expansion_worker_handle_state_rpc_active,
};

static inline void expansion_worker_state_machine(ExpansionWorker* instance) {
    ExpansionFrame rx_frame;

    while(true) {
        if(!expansion_worker_receive_frame(instance, &rx_frame)) {
            // Fires constantly and harmlessly during normal detect-pin retry
            // cycling (e.g. decoding the VGM's single-byte announce pulse as
            // an incomplete/invalid frame) - not logged to avoid competing
            // for CPU time with the UART ISR while investigating overruns.
            // The UART RX error log below (inside the error branch that sets
            // exit_reason) is the one that matters.
            break;
        }
        expansion_worker_update_priority(
            instance, rx_frame.header.type == ExpansionFrameTypeCoproc);
        if(!expansion_handlers[instance->state](instance, &rx_frame)) {
            FURI_LOG_E(
                TAG,
                "handler failed, state=%d frame_type=%u",
                instance->state,
                rx_frame.header.type);
            break;
        }
    }
}

static int32_t expansion_worker(void* context) {
    furi_assert(context);
    ExpansionWorker* instance = context;

    furi_hal_power_insomnia_enter();

    instance->serial_handle = furi_hal_serial_control_acquire(instance->serial_id);
    furi_check(instance->serial_handle);

    FURI_LOG_D(TAG, "Worker started");

    instance->state = ExpansionWorkerStateHandShake;
    instance->exit_reason = ExpansionWorkerExitReasonUnknown;

    furi_hal_serial_init(instance->serial_handle, EXPANSION_PROTOCOL_DEFAULT_BAUD_RATE);

    furi_hal_serial_dma_rx_start(
        instance->serial_handle, expansion_worker_serial_rx_dma_callback, instance, true);

    if(expansion_worker_send_heartbeat(instance)) {
        expansion_worker_state_machine(instance);
    }

    furi_hal_serial_dma_rx_stop(instance->serial_handle);

    // Release any coproc sender still waiting on its completion semaphore:
    // the link is gone, so its chunks will never be acked. Synchronized under
    // coproc_tx_mutex with expansion_worker_coproc_enqueue() so every enqueued
    // request is guaranteed to be signaled immediately on teardown and no
    // request can be enqueued after coproc_tx_closed is set.
    furi_mutex_acquire(instance->coproc_tx_mutex, FuriWaitForever);
    instance->coproc_tx_closed = true;
    if(instance->coproc_tx_active) {
        ExpansionCoprocTxRequest* req = instance->coproc_tx_active;
        instance->coproc_tx_active = NULL;
        req->success = false;
        furi_semaphore_release(req->done);
    }
    ExpansionCoprocTxRequest* stale_req = NULL;
    while(furi_message_queue_get(instance->coproc_tx_queue, &stale_req, 0) == FuriStatusOk) {
        stale_req->success = false;
        furi_semaphore_release(stale_req->done);
    }
    furi_mutex_release(instance->coproc_tx_mutex);

    if(instance->state == ExpansionWorkerStateRpcActive) {
        expansion_worker_rpc_session_close(instance);
    }

    if(instance->tx_semaphore) {
        furi_semaphore_free(instance->tx_semaphore);
        instance->tx_semaphore = NULL;
    }

    FURI_LOG_D(TAG, "Worker stopped");

    furi_hal_serial_control_release(instance->serial_handle);
    furi_hal_power_insomnia_exit();

    // Do not invoke worker callback on user-requested exit
    if((instance->exit_reason != ExpansionWorkerExitReasonUser) && (instance->callback != NULL)) {
        instance->callback(instance->cb_context, ExpansionWorkerCallbackReasonExit);
    }

    return 0;
}

ExpansionWorker* expansion_worker_alloc(FuriHalSerialId serial_id) {
    ExpansionWorker* instance = malloc(sizeof(ExpansionWorker));

    instance->thread = furi_thread_alloc_ex(
        TAG "Worker", EXPANSION_WORKER_STACK_SZIE, expansion_worker, instance);
    instance->rx_buf = furi_stream_buffer_alloc(EXPANSION_WORKER_BUFFER_SIZE, 1);
    instance->tx_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->coproc_tx_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->coproc_tx_queue = furi_message_queue_alloc(1, sizeof(ExpansionCoprocTxRequest*));
    instance->tx_semaphore = NULL;
    instance->coproc_tx_active = NULL;
    instance->coproc_tx_closed = false;
    instance->coproc_tx_chunk_next = 0;
    instance->coproc_tx_unconfirmed = 0;
    instance->serial_id = serial_id;

    instance->coproc_rx_buf = NULL;
    instance->last_rx_error_event = 0;
    instance->coproc_last_tick = 0;
    instance->coproc_priority = false;

    // Improves responsiveness in heavy games at the expense of dropped frames
    furi_thread_set_priority(instance->thread, FuriThreadPriorityLow);

    return instance;
}

void expansion_worker_free(ExpansionWorker* instance) {
    expansion_connection_baud_rate = 0;
    furi_stream_buffer_free(instance->rx_buf);
    furi_thread_join(instance->thread);
    furi_thread_free(instance->thread);
    furi_mutex_free(instance->tx_mutex);
    furi_mutex_free(instance->coproc_tx_mutex);
    furi_message_queue_free(instance->coproc_tx_queue);
    free(instance->coproc_rx_buf);
    free(instance);
}

void expansion_worker_set_callback(
    ExpansionWorker* instance,
    ExpansionWorkerCallback callback,
    void* context) {
    instance->callback = callback;
    instance->cb_context = context;
}

void expansion_worker_start(ExpansionWorker* instance) {
    furi_thread_start(instance->thread);
}

void expansion_worker_stop(ExpansionWorker* instance) {
    furi_thread_flags_set(furi_thread_get_id(instance->thread), ExpansionWorkerFlagStop);
    furi_thread_join(instance->thread);
}

uint32_t expansion_worker_coproc_wait_timeout_ms(size_t data_size) {
    return EXPANSION_PROTOCOL_TIMEOUT_MS * (expansion_worker_coproc_chunks(data_size) + 2);
}

bool expansion_worker_coproc_enqueue(ExpansionWorker* instance, ExpansionCoprocTxRequest* req) {
    furi_check(instance);
    furi_check(req);

    bool enqueued = false;
    furi_mutex_acquire(instance->coproc_tx_mutex, FuriWaitForever);
    if(!instance->coproc_tx_closed) {
        ExpansionCoprocTxRequest* req_ptr = req;
        if(furi_message_queue_put(instance->coproc_tx_queue, &req_ptr, 0) == FuriStatusOk) {
            furi_thread_flags_set(
                furi_thread_get_id(instance->thread), ExpansionWorkerFlagCoprocTx);
            enqueued = true;
        }
    }
    furi_mutex_release(instance->coproc_tx_mutex);
    return enqueued;
}

void expansion_worker_coproc_cancel(ExpansionWorker* instance, ExpansionCoprocTxRequest* req) {
    furi_check(instance);
    furi_check(req);

    furi_mutex_acquire(instance->coproc_tx_mutex, FuriWaitForever);
    if(instance->coproc_tx_active == req) {
        instance->coproc_tx_active = NULL;
    } else {
        ExpansionCoprocTxRequest* queued_req = NULL;
        if(furi_message_queue_get(instance->coproc_tx_queue, &queued_req, 0) == FuriStatusOk) {
            if(queued_req != req) {
                furi_message_queue_put(instance->coproc_tx_queue, &queued_req, 0);
            }
        }
    }
    furi_mutex_release(instance->coproc_tx_mutex);
}

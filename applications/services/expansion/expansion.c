#include "expansion.h"

#include <furi_hal_sd.h>
#include <furi_hal_serial_control.h>

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/api_lock.h>

#include "expansion_coproc.h"
#include "expansion_worker.h"
#include "expansion_settings.h"
#include "expansion_module_present.h"

#define TAG "ExpansionSrv"

#define EXPANSION_CONTROL_QUEUE_SIZE (8UL)
#define EXPANSION_CONTROL_STACK_SIZE (768UL)

// Written only by the control thread, read from anywhere.
static volatile bool expansion_module_present = false;
static volatile bool expansion_connection_established = false;

bool expansion_is_module_present(void) {
    return expansion_module_present;
}

bool expansion_is_connection_established(void) {
    return expansion_connection_established;
}

// Asked by the SD HAL before an I/O error retry cuts ext3.3V (header pin 9).
static bool expansion_sd_power_reset_allowed(void) {
    return !expansion_module_present;
}

typedef enum {
    ExpansionStateDisabled,
    ExpansionStateEnabled,
    ExpansionStateRunning,
    ExpansionStateConnectionEstablished,
} ExpansionState;

typedef enum {
    ExpansionMessageTypeEnable,
    ExpansionMessageTypeDisable,
    ExpansionMessageTypeSetListenSerial,
    ExpansionMessageTypeReloadSettings,
    ExpansionMessageTypeModuleConnected,
    ExpansionMessageTypeModuleDisconnected,
    ExpansionMessageTypeConnectionEstablished,
    ExpansionMessageTypeIsConnected,
    ExpansionMessageTypeCoprocSend,
    ExpansionMessageTypeCoprocCancel,
    ExpansionMessageTypeRelink,
} ExpansionMessageType;

// Points to a struct on the calling thread's stack; the handler validates
// connection state, enqueues ::req to the worker, and sets ::enqueued before
// api_lock is unlocked immediately. The caller thread then waits on req->done.
typedef struct {
    ExpansionCoprocTxRequest* req;
    bool enqueued;
} ExpansionMessageCoprocSend;

typedef union {
    FuriHalSerialId serial_id;
    bool* is_connected;
    ExpansionMessageCoprocSend* coproc_send;
    ExpansionCoprocTxRequest* coproc_cancel;
} ExpansionMessageData;

typedef struct {
    ExpansionMessageType type;
    ExpansionMessageData data;
    FuriApiLock api_lock;
} ExpansionMessage;

struct Expansion {
    FuriThread* thread;
    FuriMessageQueue* queue;
    FuriHalSerialId serial_id;
    ExpansionWorker* worker;
    ExpansionState state;
};

// An app's own look at job results, see expansion_set_coproc_callback(). The
// coproc service doesn't use it, so an app can't take the results away from it.
static ExpansionCoprocCallback expansion_coproc_callback = NULL;
static void* expansion_coproc_callback_context = NULL;

static const char* const expansion_uart_names[] = {
    "USART",
    "LPUART",
};

// Called from the serial control thread
static void expansion_detect_callback(void* context) {
    furi_assert(context);
    Expansion* instance = context;

    ExpansionMessage message = {
        .type = ExpansionMessageTypeModuleConnected,
        .api_lock = NULL, // Not locking the API here to avoid a deadlock
    };

    // Not waiting for available queue space, discarding message if there is none
    const FuriStatus status = furi_message_queue_put(instance->queue, &message, 0);
    UNUSED(status);
}

static void expansion_worker_callback(void* context, ExpansionWorkerCallbackReason reason) {
    furi_assert(context);
    Expansion* instance = context;

    ExpansionMessage message;
    switch(reason) {
    case ExpansionWorkerCallbackReasonExit:
        message.type = ExpansionMessageTypeModuleDisconnected;
        message.api_lock = NULL; // Not locking the API here to avoid a deadlock
        break;

    case ExpansionWorkerCallbackReasonConnected:
        message.type = ExpansionMessageTypeConnectionEstablished;
        message.api_lock = api_lock_alloc_locked();
        break;
    };

    const FuriStatus status = furi_message_queue_put(instance->queue, &message, FuriWaitForever);
    furi_check(status == FuriStatusOk);
}

static void
    expansion_control_handler_enable(Expansion* instance, const ExpansionMessageData* data) {
    UNUSED(data);

    if(instance->state != ExpansionStateDisabled) {
        return;
    }

    ExpansionSettings settings;
    expansion_settings_load(&settings);

    if(settings.uart_index < FuriHalSerialIdMax) {
        instance->state = ExpansionStateEnabled;
        instance->serial_id = settings.uart_index;
        furi_hal_serial_control_set_expansion_callback(
            instance->serial_id, expansion_detect_callback, instance);

        FURI_LOG_D(TAG, "Detection enabled on %s", expansion_uart_names[instance->serial_id]);
    }
}

static void
    expansion_control_handler_disable(Expansion* instance, const ExpansionMessageData* data) {
    UNUSED(data);
    if(instance->state == ExpansionStateDisabled) {
        return;
    } else if(
        instance->state == ExpansionStateRunning ||
        instance->state == ExpansionStateConnectionEstablished) {
        expansion_worker_stop(instance->worker);
        expansion_worker_free(instance->worker);
    } else {
        furi_hal_serial_control_set_expansion_callback(instance->serial_id, NULL, NULL);
    }

    instance->state = ExpansionStateDisabled;

    FURI_LOG_D(TAG, "Detection disabled");
}

static void expansion_control_handler_set_listen_serial(
    Expansion* instance,
    const ExpansionMessageData* data) {
    if(instance->state != ExpansionStateDisabled && instance->serial_id == data->serial_id) {
        return;

    } else if(
        instance->state == ExpansionStateRunning ||
        instance->state == ExpansionStateConnectionEstablished) {
        expansion_worker_stop(instance->worker);
        expansion_worker_free(instance->worker);

    } else if(instance->state == ExpansionStateEnabled) {
        furi_hal_serial_control_set_expansion_callback(instance->serial_id, NULL, NULL);
    }

    instance->state = ExpansionStateEnabled;
    instance->serial_id = data->serial_id;

    furi_hal_serial_control_set_expansion_callback(
        instance->serial_id, expansion_detect_callback, instance);

    FURI_LOG_D(TAG, "Listen serial changed to %s", expansion_uart_names[instance->serial_id]);
}

static void expansion_control_handler_reload_settings(
    Expansion* instance,
    const ExpansionMessageData* data) {
    UNUSED(data);

    ExpansionSettings settings;
    expansion_settings_load(&settings);

    if(settings.uart_index < FuriHalSerialIdMax) {
        const ExpansionMessageData data = {
            .serial_id = settings.uart_index,
        };

        expansion_control_handler_set_listen_serial(instance, &data);

    } else {
        expansion_control_handler_disable(instance, NULL);
    }
}

static void expansion_control_handler_module_connected(
    Expansion* instance,
    const ExpansionMessageData* data) {
    UNUSED(data);
    if(instance->state != ExpansionStateEnabled) {
        return;
    }

    furi_hal_serial_control_set_expansion_callback(instance->serial_id, NULL, NULL);

    instance->state = ExpansionStateRunning;
    instance->worker = expansion_worker_alloc(instance->serial_id);

    expansion_worker_set_callback(instance->worker, expansion_worker_callback, instance);
    expansion_worker_start(instance->worker);
}

static void expansion_control_handler_module_disconnected(
    Expansion* instance,
    const ExpansionMessageData* data) {
    UNUSED(data);
    if(instance->state != ExpansionStateRunning &&
       instance->state != ExpansionStateConnectionEstablished) {
        return;
    }

    instance->state = ExpansionStateEnabled;
    expansion_worker_free(instance->worker);
    furi_hal_serial_control_set_expansion_callback(
        instance->serial_id, expansion_detect_callback, instance);
}

static void expansion_control_handler_connection_established(
    Expansion* instance,
    const ExpansionMessageData* data) {
    UNUSED(data);
    if(instance->state != ExpansionStateRunning) {
        return;
    }

    instance->state = ExpansionStateConnectionEstablished;
}

static void
    expansion_control_handler_is_connected(Expansion* instance, const ExpansionMessageData* data) {
    *data->is_connected = instance->state == ExpansionStateConnectionEstablished;
}

static void
    expansion_control_handler_coproc_send(Expansion* instance, const ExpansionMessageData* data) {
    ExpansionMessageCoprocSend* send = data->coproc_send;

    if(instance->state != ExpansionStateConnectionEstablished) {
        send->enqueued = false;
        return;
    }

    send->enqueued = expansion_worker_coproc_enqueue(instance->worker, send->req);
}

static void
    expansion_control_handler_coproc_cancel(Expansion* instance, const ExpansionMessageData* data) {
    if(instance->state == ExpansionStateRunning ||
       instance->state == ExpansionStateConnectionEstablished) {
        expansion_worker_coproc_cancel(instance->worker, data->coproc_cancel);
    }
}

static void
    expansion_control_handler_relink(Expansion* instance, const ExpansionMessageData* data) {
    UNUSED(data);
    if(instance->state != ExpansionStateConnectionEstablished) {
        return;
    }

    expansion_worker_stop(instance->worker);
    expansion_control_handler_module_disconnected(instance, NULL);
}

typedef void (*ExpansionControlHandler)(Expansion*, const ExpansionMessageData*);

static const ExpansionControlHandler expansion_control_handlers[] = {
    [ExpansionMessageTypeEnable] = expansion_control_handler_enable,
    [ExpansionMessageTypeDisable] = expansion_control_handler_disable,
    [ExpansionMessageTypeSetListenSerial] = expansion_control_handler_set_listen_serial,
    [ExpansionMessageTypeReloadSettings] = expansion_control_handler_reload_settings,
    [ExpansionMessageTypeModuleConnected] = expansion_control_handler_module_connected,
    [ExpansionMessageTypeModuleDisconnected] = expansion_control_handler_module_disconnected,
    [ExpansionMessageTypeConnectionEstablished] = expansion_control_handler_connection_established,
    [ExpansionMessageTypeIsConnected] = expansion_control_handler_is_connected,
    [ExpansionMessageTypeCoprocSend] = expansion_control_handler_coproc_send,
    [ExpansionMessageTypeCoprocCancel] = expansion_control_handler_coproc_cancel,
    [ExpansionMessageTypeRelink] = expansion_control_handler_relink,
};

static int32_t expansion_control(void* context) {
    furi_assert(context);
    Expansion* instance = context;

    for(;;) {
        ExpansionMessage message;

        FuriStatus status = furi_message_queue_get(instance->queue, &message, FuriWaitForever);
        furi_check(status == FuriStatusOk);

        furi_check(message.type < COUNT_OF(expansion_control_handlers));
        expansion_control_handlers[message.type](instance, &message.data);
        expansion_module_present = instance->state == ExpansionStateRunning ||
                                   instance->state == ExpansionStateConnectionEstablished;
        expansion_connection_established = instance->state == ExpansionStateConnectionEstablished;

        if(message.api_lock != NULL) {
            api_lock_unlock(message.api_lock);
        }
    }

    return 0;
}

static Expansion* expansion_alloc(void) {
    Expansion* instance = malloc(sizeof(Expansion));

    instance->queue =
        furi_message_queue_alloc(EXPANSION_CONTROL_QUEUE_SIZE, sizeof(ExpansionMessage));
    instance->thread =
        furi_thread_alloc_ex(TAG, EXPANSION_CONTROL_STACK_SIZE, expansion_control, instance);

    return instance;
}

static void expansion_storage_callback(const void* message, void* context) {
    furi_assert(context);

    const StorageEvent* event = message;
    Expansion* instance = context;

    if(event->type == StorageEventTypeCardMount) {
        ExpansionMessage em = {
            .type = ExpansionMessageTypeReloadSettings,
            .api_lock = NULL,
        };

        furi_check(furi_message_queue_put(instance->queue, &em, FuriWaitForever) == FuriStatusOk);
    }
}

void expansion_on_system_start(void* arg) {
    UNUSED(arg);

    furi_hal_sd_set_power_reset_guard(expansion_sd_power_reset_allowed);

    Expansion* instance = expansion_alloc();
    furi_record_create(RECORD_EXPANSION, instance);
    furi_thread_start(instance->thread);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    furi_pubsub_subscribe(storage_get_pubsub(storage), expansion_storage_callback, instance);

    if(storage_sd_status(storage) != FSE_OK) {
        FURI_LOG_D(TAG, "SD Card not ready, skipping settings");
        return;
    }

    expansion_enable(instance);
}

// Public API functions

void expansion_enable(Expansion* instance) {
    furi_check(instance);

    ExpansionMessage message = {
        .type = ExpansionMessageTypeEnable,
        .api_lock = api_lock_alloc_locked(),
    };

    furi_message_queue_put(instance->queue, &message, FuriWaitForever);
    api_lock_wait_unlock_and_free(message.api_lock);
}

void expansion_disable(Expansion* instance) {
    furi_check(instance);

    ExpansionMessage message = {
        .type = ExpansionMessageTypeDisable,
        .api_lock = api_lock_alloc_locked(),
    };

    furi_message_queue_put(instance->queue, &message, FuriWaitForever);
    api_lock_wait_unlock_and_free(message.api_lock);
}

bool expansion_is_connected(Expansion* instance) {
    furi_check(instance);
    bool is_connected;

    ExpansionMessage message = {
        .type = ExpansionMessageTypeIsConnected,
        .data.is_connected = &is_connected,
        .api_lock = api_lock_alloc_locked(),
    };

    furi_message_queue_put(instance->queue, &message, FuriWaitForever);
    api_lock_wait_unlock_and_free(message.api_lock);

    return is_connected;
}

void expansion_relink(void) {
    Expansion* instance = furi_record_open(RECORD_EXPANSION);
    const ExpansionMessage message = {
        .type = ExpansionMessageTypeRelink,
        .api_lock = NULL, // The caller doesn't wait
    };
    furi_message_queue_put(instance->queue, &message, 0);
    furi_record_close(RECORD_EXPANSION);
}

void expansion_set_listen_serial(Expansion* instance, FuriHalSerialId serial_id) {
    furi_check(instance);
    furi_check(serial_id < FuriHalSerialIdMax);

    ExpansionMessage message = {
        .type = ExpansionMessageTypeSetListenSerial,
        .data.serial_id = serial_id,
        .api_lock = api_lock_alloc_locked(),
    };

    furi_message_queue_put(instance->queue, &message, FuriWaitForever);
    api_lock_wait_unlock_and_free(message.api_lock);
}

void expansion_set_coproc_callback(
    Expansion* instance,
    ExpansionCoprocCallback callback,
    void* context) {
    furi_check(instance);

    // Keeps the pair consistent. A message that is on its way at this moment
    // may still reach the old callback.
    FURI_CRITICAL_ENTER();
    expansion_coproc_callback = callback;
    expansion_coproc_callback_context = context;
    FURI_CRITICAL_EXIT();
}

void expansion_coproc_dispatch(const ExpansionCoprocMessage* message) {
    coproc_handle_message(message);

    FURI_CRITICAL_ENTER();
    const ExpansionCoprocCallback callback = expansion_coproc_callback;
    void* context = expansion_coproc_callback_context;
    FURI_CRITICAL_EXIT();
    if(callback && !message->is_event) {
        callback(context, message->job_id, message->is_error, message->data, message->data_size);
    }
}

bool expansion_coproc_send(
    Expansion* instance,
    uint16_t job_id,
    uint8_t task_type,
    const uint8_t* data,
    size_t data_size) {
    return expansion_coproc_send_windowed(instance, job_id, task_type, data, data_size, 1);
}

bool expansion_coproc_send_windowed(
    Expansion* instance,
    uint16_t job_id,
    uint8_t task_type,
    const uint8_t* data,
    size_t data_size,
    uint8_t window) {
    furi_check(instance);
    if(data_size > EXPANSION_WORKER_COPROC_MAX_MESSAGE_SIZE) return false;

    ExpansionCoprocTxRequest req = {
        .job_id = job_id,
        .task_type = task_type,
        .data = data,
        .data_size = data_size,
        .window = window,
        .success = false,
        .done = furi_semaphore_alloc(1, 0),
    };

    ExpansionMessageCoprocSend send = {
        .req = &req,
        .enqueued = false,
    };

    ExpansionMessage message = {
        .type = ExpansionMessageTypeCoprocSend,
        .data.coproc_send = &send,
        .api_lock = api_lock_alloc_locked(),
    };

    // Hand off the request via the control thread, which validates connection
    // state, enqueues to the worker non-blockingly, and unlocks api_lock
    // immediately so control messages are never stalled by the transfer.
    furi_message_queue_put(instance->queue, &message, FuriWaitForever);
    api_lock_wait_unlock_and_free(message.api_lock);

    bool success = false;
    if(send.enqueued) {
        const uint32_t wait_ms = expansion_worker_coproc_wait_timeout_ms(data_size);
        FuriStatus done_status = furi_semaphore_acquire(req.done, furi_ms_to_ticks(wait_ms));
        if(done_status != FuriStatusOk) {
            // Timed out: detach &req from the worker via the control thread
            // before returning so the worker can never touch stack memory.
            ExpansionMessage cancel_msg = {
                .type = ExpansionMessageTypeCoprocCancel,
                .data.coproc_cancel = &req,
                .api_lock = api_lock_alloc_locked(),
            };
            furi_message_queue_put(instance->queue, &cancel_msg, FuriWaitForever);
            api_lock_wait_unlock_and_free(cancel_msg.api_lock);

            done_status = furi_semaphore_acquire(req.done, 0);
        }
        if(done_status == FuriStatusOk) {
            success = req.success;
        }
    }

    furi_semaphore_free(req.done);
    return success;
}

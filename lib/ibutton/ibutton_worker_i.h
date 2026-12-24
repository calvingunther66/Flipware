/**
 * @file ibutton_worker_i.h
 * 
 * iButton worker, internal definitions 
 */

#pragma once

#include <core/thread.h>
#include <core/message_queue.h>
#include <one_wire/one_wire_host.h>

#include "ibutton_worker.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint32_t quant;
    void (*const start)(iButtonWorker* worker);
    void (*const tick)(iButtonWorker* worker);
    void (*const stop)(iButtonWorker* worker);
} iButtonWorkerModeType;

typedef enum {
    iButtonWorkerModeIdle,
    iButtonWorkerModeRead,
    iButtonWorkerModeWriteId,
    iButtonWorkerModeWriteCopy,
    iButtonWorkerModeEmulate,
    iButtonWorkerModeErase,
} iButtonWorkerMode;

struct iButtonWorker {
    iButtonKey* key;
    iButtonProtocols* protocols;
    iButtonWorkerMode mode_index;
    FuriMessageQueue* messages;
    FuriThread* thread;

    iButtonWorkerReadCallback read_cb;
    iButtonWorkerWriteCallback write_cb;
    iButtonWorkerEmulateCallback emulate_cb;
    iButtonWorkerEraseCallback erase_cb;

    iButtonWriteTargetMask write_target_mask;
    /** Set once the app calls ibutton_worker_set_write_targets(): only such an app knows
     *  iButtonWorkerWriteStartTarget, so only it is sent one. */
    bool write_targets_opted_in;
    // iButtonWriteTargetMax until a target is attempted; the name is derived, not copied.
    iButtonWriteTarget write_target;

    OneWireHost* erase_host;
    iButtonKey* erase_key;
    iButtonWorkerEraseResult erase_last_result;

    void* cb_ctx;
};

extern const iButtonWorkerModeType ibutton_worker_modes[];

void ibutton_worker_switch_mode(iButtonWorker* worker, iButtonWorkerMode mode);

#ifdef __cplusplus
}
#endif

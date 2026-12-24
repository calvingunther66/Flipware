#include "ibutton_worker_i.h"

#include <core/check.h>
#include <core/kernel.h>
#include <core/record.h>

#include <furi_hal_ibutton.h>
#include <furi_hal_resources.h>
#include <furi_hal_rfid.h>
#include <one_wire/one_wire_host.h>
#include <power/power_service/power.h>

#include "ibutton_protocols.h"
#include "protocols/blanks/tm01x.h"

#define IBUTTON_ERASE_UNLOCK_ATTEMPTS 3U

static void ibutton_worker_mode_idle_start(iButtonWorker* worker);
static void ibutton_worker_mode_idle_tick(iButtonWorker* worker);
static void ibutton_worker_mode_idle_stop(iButtonWorker* worker);

static void ibutton_worker_mode_emulate_start(iButtonWorker* worker);
static void ibutton_worker_mode_emulate_tick(iButtonWorker* worker);
static void ibutton_worker_mode_emulate_stop(iButtonWorker* worker);

static void ibutton_worker_mode_read_start(iButtonWorker* worker);
static void ibutton_worker_mode_read_tick(iButtonWorker* worker);
static void ibutton_worker_mode_read_stop(iButtonWorker* worker);

static void ibutton_worker_mode_write_common_start(iButtonWorker* worker);
static void ibutton_worker_mode_write_id_tick(iButtonWorker* worker);
static void ibutton_worker_mode_write_copy_tick(iButtonWorker* worker);
static void ibutton_worker_mode_write_common_stop(iButtonWorker* worker);

static void ibutton_worker_mode_erase_start(iButtonWorker* worker);
static void ibutton_worker_mode_erase_tick(iButtonWorker* worker);
static void ibutton_worker_mode_erase_stop(iButtonWorker* worker);

const iButtonWorkerModeType ibutton_worker_modes[] = {
    {
        .quant = FuriWaitForever,
        .start = ibutton_worker_mode_idle_start,
        .tick = ibutton_worker_mode_idle_tick,
        .stop = ibutton_worker_mode_idle_stop,
    },
    {
        .quant = 100,
        .start = ibutton_worker_mode_read_start,
        .tick = ibutton_worker_mode_read_tick,
        .stop = ibutton_worker_mode_read_stop,
    },
    {
        .quant = 1000,
        .start = ibutton_worker_mode_write_common_start,
        .tick = ibutton_worker_mode_write_id_tick,
        .stop = ibutton_worker_mode_write_common_stop,
    },
    {
        .quant = 1000,
        .start = ibutton_worker_mode_write_common_start,
        .tick = ibutton_worker_mode_write_copy_tick,
        .stop = ibutton_worker_mode_write_common_stop,
    },
    {
        .quant = 1000,
        .start = ibutton_worker_mode_emulate_start,
        .tick = ibutton_worker_mode_emulate_tick,
        .stop = ibutton_worker_mode_emulate_stop,
    },
    {
        .quant = 100,
        .start = ibutton_worker_mode_erase_start,
        .tick = ibutton_worker_mode_erase_tick,
        .stop = ibutton_worker_mode_erase_stop,
    },
};

/*********************** IDLE ***********************/

void ibutton_worker_mode_idle_start(iButtonWorker* worker) {
    UNUSED(worker);
}

void ibutton_worker_mode_idle_tick(iButtonWorker* worker) {
    UNUSED(worker);
}

void ibutton_worker_mode_idle_stop(iButtonWorker* worker) {
    UNUSED(worker);
}

/*********************** READ ***********************/

void ibutton_worker_mode_read_start(iButtonWorker* worker) {
    UNUSED(worker);
    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, true);
    furi_record_close(RECORD_POWER);
}

void ibutton_worker_mode_read_tick(iButtonWorker* worker) {
    if(ibutton_protocols_read(worker->protocols, worker->key)) {
        if(worker->read_cb != NULL) {
            worker->read_cb(worker->cb_ctx);
        }

        ibutton_worker_switch_mode(worker, iButtonWorkerModeIdle);
    }
}

void ibutton_worker_mode_read_stop(iButtonWorker* worker) {
    UNUSED(worker);
    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, false);
    furi_record_close(RECORD_POWER);
}

/*********************** EMULATE ***********************/

void ibutton_worker_mode_emulate_start(iButtonWorker* worker) {
    furi_assert(worker->key);

    furi_hal_rfid_pins_reset();
    furi_hal_rfid_pin_pull_pulldown();

    ibutton_protocols_emulate_start(worker->protocols, worker->key);
}

void ibutton_worker_mode_emulate_tick(iButtonWorker* worker) {
    UNUSED(worker);
}

void ibutton_worker_mode_emulate_stop(iButtonWorker* worker) {
    furi_assert(worker->key);

    ibutton_protocols_emulate_stop(worker->protocols, worker->key);

    furi_hal_rfid_pins_reset();
}

/*********************** WRITE ***********************/

// One spelling for the four places a write reports, and the only place that reads the
// callback pointer.
static void ibutton_worker_write_report(iButtonWorker* worker, iButtonWorkerWriteResult result) {
    if(worker->write_cb) worker->write_cb(worker->cb_ctx, result);
}

void ibutton_worker_mode_write_common_start(iButtonWorker* worker) {
    // Not carried over from the previous write, which was a different blank.
    worker->write_target = iButtonWriteTargetMax;

    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, true);
    furi_record_close(RECORD_POWER);
}

// Record the blank type now being attempted and notify the UI. Runs on the worker thread,
// outside the critical section the write itself uses.
static void ibutton_worker_write_set_target(iButtonWriteTarget target, void* context) {
    iButtonWorker* worker = context;

    worker->write_target = target;
    // An app built before write targets existed has never heard of this result and may take
    // it for a failed write, so it only goes to apps that opted in.
    if(!worker->write_cb || !worker->write_targets_opted_in) return;

    ibutton_worker_write_report(worker, iButtonWorkerWriteStartTarget);
    // The next attempt masks the scheduler for most of a second, so the app and GUI threads
    // have to be scheduled and the frame drawn before it starts, or the screen stays on the
    // previous blank type for the whole attempt. Empirical.
    furi_delay_ms(50);
}

void ibutton_worker_mode_write_id_tick(iButtonWorker* worker) {
    furi_assert(worker->key);

    // Nothing enabled that can carry this key: the loop below would simply do nothing,
    // which on screen is indistinguishable from no blank on the reader.
    const iButtonWriteTargetMask supported =
        ibutton_protocols_get_write_targets(worker->protocols, worker->key);
    if((supported & worker->write_target_mask) == 0) {
        // Terminal, unlike every other result here: nothing can change while this screen is
        // up, so reporting it once per tick would rebuild the screen once a second forever.
        ibutton_worker_write_report(worker, iButtonWorkerWriteNoEnabledTarget);
        ibutton_worker_switch_mode(worker, iButtonWorkerModeIdle);
        return;
    }

    const iButtonWriteTargetContext write_ctx = {
        .mask = worker->write_target_mask,
        .target_cb = ibutton_worker_write_set_target,
        .context = worker,
    };

    const bool success =
        ibutton_protocols_write_id_targets(worker->protocols, worker->key, &write_ctx);
    // TODO FL-3527: pass a proper result to the callback
    ibutton_worker_write_report(
        worker, success ? iButtonWorkerWriteOK : iButtonWorkerWriteNoDetect);
}

void ibutton_worker_mode_write_copy_tick(iButtonWorker* worker) {
    furi_assert(worker->key);

    const bool success = ibutton_protocols_write_copy(worker->protocols, worker->key);
    // TODO FL-3527: pass a proper result to the callback
    ibutton_worker_write_report(
        worker, success ? iButtonWorkerWriteOK : iButtonWorkerWriteNoDetect);
}

void ibutton_worker_mode_write_common_stop(iButtonWorker* worker) { //-V524
    UNUSED(worker);
    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, false);
    furi_record_close(RECORD_POWER);
}

/*********************** ERASE ***********************/

static void ibutton_worker_erase_report(iButtonWorker* worker, iButtonWorkerEraseResult result) {
    worker->erase_last_result = result;
    if(worker->erase_cb) worker->erase_cb(worker->cb_ctx, result);
}

static void ibutton_worker_mode_erase_start(iButtonWorker* worker) {
    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, true);
    furi_record_close(RECORD_POWER);

    worker->erase_host = onewire_host_alloc(&gpio_ibutton);
    worker->erase_key = ibutton_key_alloc(ibutton_protocols_get_max_data_size(worker->protocols));
    worker->erase_last_result = iButtonWorkerEraseWaiting;
}

static void ibutton_worker_mode_erase_tick(iButtonWorker* worker) {
    OneWireHost* host = worker->erase_host;
    iButtonKey* key = worker->erase_key;
    furi_assert(host);
    furi_assert(key);

    // First probe Dallas 1-Wire 0x33 so already-writable blanks are reported without
    // sending any unlock commands that might disturb them.
    onewire_host_start(host);
    furi_delay_ms(10);

    FURI_CRITICAL_ENTER();
    const bool dallas_present = tm01x_check_dallas(host);
    onewire_host_stop(host);
    FURI_CRITICAL_EXIT();

    furi_hal_ibutton_pin_reset();
    furi_hal_rfid_pins_reset();

    if(dallas_present) {
        if(worker->erase_last_result != iButtonWorkerEraseAlreadyWritable) {
            ibutton_worker_erase_report(worker, iButtonWorkerEraseAlreadyWritable);
        }
        return;
    }

    // Read via ibutton_protocols to detect Cyfral or Metakom on the analog comparator.
    if(!ibutton_protocols_read(worker->protocols, key)) {
        if(worker->erase_last_result != iButtonWorkerEraseWaiting) {
            ibutton_worker_erase_report(worker, iButtonWorkerEraseWaiting);
        }
        return;
    }

    const iButtonProtocolId id = ibutton_key_get_protocol_id(key);
    const iButtonProtocolId cyfral_id =
        ibutton_protocols_get_id_by_name(worker->protocols, "Cyfral");
    const iButtonProtocolId metakom_id =
        ibutton_protocols_get_id_by_name(worker->protocols, "Metakom");

    Tm01xMode mode;
    if(id == cyfral_id && cyfral_id != iButtonProtocolIdInvalid) {
        mode = Tm01xModeCyfral;
    } else if(id == metakom_id && metakom_id != iButtonProtocolIdInvalid) {
        mode = Tm01xModeMetakom;
    } else {
        // Any other readable protocol (e.g. Dallas key touched mid-tick) is already in 1-Wire mode.
        if(worker->erase_last_result != iButtonWorkerEraseAlreadyWritable) {
            ibutton_worker_erase_report(worker, iButtonWorkerEraseAlreadyWritable);
        }
        return;
    }

    // If the previous attempt on this contact already failed, keep showing Failure until the
    // user lifts the key rather than flickering Detecting/Erasing/Failure continuously.
    if(worker->erase_last_result == iButtonWorkerEraseFailure) {
        return;
    }

    // Notify GUI outside critical sections so the screen can repaint before 1-Wire signaling.
    ibutton_worker_erase_report(worker, iButtonWorkerEraseDetecting);
    furi_delay_ms(50);

    ibutton_worker_erase_report(worker, iButtonWorkerEraseErasing);
    furi_delay_ms(50);

    bool unlocked = false;
    for(size_t attempt = 0; attempt < IBUTTON_ERASE_UNLOCK_ATTEMPTS && !unlocked; ++attempt) {
        onewire_host_start(host);
        furi_delay_ms(50);

        FURI_CRITICAL_ENTER();
        unlocked = tm01x_unlock(host, mode);
        onewire_host_stop(host);
        FURI_CRITICAL_EXIT();

        furi_hal_ibutton_pin_reset();
        furi_hal_rfid_pins_reset();

        if(!unlocked) {
            furi_delay_ms(50);
        }
    }

    if(unlocked) {
        ibutton_worker_erase_report(worker, iButtonWorkerEraseSuccess);
        ibutton_worker_switch_mode(worker, iButtonWorkerModeIdle);
    } else {
        ibutton_worker_erase_report(worker, iButtonWorkerEraseFailure);
    }
}

static void ibutton_worker_mode_erase_stop(iButtonWorker* worker) {
    if(worker->erase_host) {
        onewire_host_stop(worker->erase_host);
        onewire_host_free(worker->erase_host);
        worker->erase_host = NULL;
    }

    if(worker->erase_key) {
        ibutton_key_free(worker->erase_key);
        worker->erase_key = NULL;
    }

    furi_hal_ibutton_pin_reset();
    furi_hal_rfid_pins_reset();

    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, false);
    furi_record_close(RECORD_POWER);
}

#pragma once

#include <furi.h>
#include <toolbox/api_lock.h>
#include <stdint.h>

const char* furi_thread_get_appid(FuriThreadId thread_id);
void furi_pubsub_publish(FuriPubSub* pubsub, void* message);
uint32_t furi_hal_rtc_get_timestamp(void);

static inline void api_lock_unlock(FuriApiLock lock) {
    (void)lock;
}

static inline void api_lock_free(FuriApiLock lock) {
    (void)lock;
}

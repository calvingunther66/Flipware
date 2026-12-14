#pragma once
#include <stdint.h>

typedef void* FuriApiLock;

static inline FuriApiLock api_lock_alloc_locked(void) {
    return (FuriApiLock)1;
}

static inline void api_lock_wait_unlock_and_free(FuriApiLock lock) {
    (void)lock;
}

#pragma once
#include <furi.h>
#include <lib/flipper_format/flipper_format.h>

typedef struct SubGhzWorker SubGhzWorker;
typedef void (*SubGhzWorkerOverrunCallback)(void* context);
typedef void (*SubGhzWorkerPairCallback)(void* context, bool level, uint32_t duration);

SubGhzWorker* subghz_worker_alloc(void);
void subghz_worker_free(SubGhzWorker* instance);
void subghz_worker_set_overrun_callback(SubGhzWorker* instance, SubGhzWorkerOverrunCallback cb);
void subghz_worker_set_pair_callback(SubGhzWorker* instance, SubGhzWorkerPairCallback cb);
void subghz_worker_set_context(SubGhzWorker* instance, void* context);
void subghz_worker_start(SubGhzWorker* instance);
void subghz_worker_stop(SubGhzWorker* instance);
bool subghz_worker_is_running(SubGhzWorker* instance);
void subghz_worker_rx_callback(bool level, uint32_t duration, void* context);

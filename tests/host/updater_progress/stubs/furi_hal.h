#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    FuriHalRtcBootModeNormal = 0,
    FuriHalRtcBootModePreUpdate,
    FuriHalRtcBootModeUpdate,
    FuriHalRtcBootModePostUpdate,
} FuriHalRtcBootMode;

typedef struct FuriThread FuriThread;
typedef enum {
    FuriThreadStateStopped = 0,
    FuriThreadStateRunning,
} FuriThreadState;
typedef int32_t (*FuriThreadCallback)(void* context);
typedef void (*FuriThreadStateCallback)(FuriThread* thread, FuriThreadState state, void* context);

void furi_delay_ms(uint32_t milliseconds);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_free(FuriThread* thread);
void furi_thread_set_state_callback(FuriThread* thread, FuriThreadStateCallback callback);
void furi_thread_set_callback(FuriThread* thread, FuriThreadCallback callback);
void furi_thread_start(FuriThread* thread);
void furi_thread_join(FuriThread* thread);
FuriThreadState furi_thread_get_state(FuriThread* thread);
int32_t furi_thread_get_return_code(FuriThread* thread);

void furi_hal_power_reset(void);
FuriHalRtcBootMode furi_hal_rtc_get_boot_mode(void);
bool furi_hal_version_do_i_belong_here(void);
uint8_t furi_hal_version_get_hw_target(void);

/* Just enough of the firmware for module_slot.c to run on the host, on top of a model of
 * the STM32WB55 flash (see test_module_slot_flash.c). */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define furi_check(x)   assert(x)
#define EXT_PATH(p)     "/ext/" p
#define FURI_LOG_I      shim_log
#define FURI_LOG_E      shim_log
#define RECORD_GUI      "gui"
#define RECORD_STORAGE  "storage"
#define FuriWaitForever 0xFFFFFFFFU
#define MIN(a, b)       ((a) < (b) ? (a) : (b))

static inline void shim_log(const char* tag, const char* format, ...) {
    (void)tag;
    (void)format;
}

typedef struct FuriMutex FuriMutex;
typedef struct Gui Gui;
typedef struct Canvas Canvas;
typedef struct Storage Storage;
typedef struct File File;
typedef enum {
    FuriStatusOk
} FuriStatus;
typedef enum {
    FuriMutexTypeNormal
} FuriMutexType;
enum {
    FSAM_READ,
    FSOM_OPEN_EXISTING,
    FontSecondary,
    AlignCenter
};

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* mutex);
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* mutex);
int32_t furi_kernel_lock(void);
int32_t furi_kernel_unlock(void);
uint32_t furi_get_tick(void);

bool furi_record_exists(const char* name);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);

typedef enum {
    GapStateUninitialized,
    GapStateIdle,
    GapStateStartingAdv,
    GapStateAdvFast,
    GapStateAdvLowPower,
    GapStateConnected,
} GapState;
GapState gap_get_state(void);
void furi_hal_bt_start_advertising(void);
void furi_hal_bt_stop_advertising(void);

size_t memmgr_heap_get_max_free_block(void);

Canvas* gui_direct_draw_acquire(Gui* gui);
void gui_direct_draw_release(Gui* gui);
void canvas_set_font(Canvas* canvas, int font);
void canvas_draw_str_aligned(Canvas* canvas, int x, int y, int h, int v, const char* str);
void canvas_commit(Canvas* canvas);

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(File* file, const char* path, int access, int mode);
bool storage_file_seek(File* file, uint32_t offset, bool from_start);
size_t storage_file_read(File* file, void* buffer, size_t size);
uint64_t storage_file_size(File* file);
bool storage_file_exists(Storage* storage, const char* path);

size_t furi_hal_flash_get_page_size(void);
size_t furi_hal_flash_get_cycles_count(void);
int16_t furi_hal_flash_get_page_number(size_t address);
void furi_hal_flash_erase(uint8_t page);
void furi_hal_flash_write_dword(size_t address, uint64_t data);
void furi_hal_flash_program_page(uint8_t page, const uint8_t* data, uint16_t length);

static inline uint32_t crc32_calc_buffer(uint32_t crc, const void* buffer, size_t size) {
    const uint8_t* data = buffer;
    crc = ~crc;
    while(size--) {
        crc ^= *data++;
        for(int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

#pragma once
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)   ((void)(x))
#define COUNT_OF(x) (sizeof(x) / sizeof((x)[0]))

#define furi_assert(x) assert(x)
#define furi_check(x)  assert(x)

#define FURI_LOG_E(tag, fmt, ...) ((void)0)
#define FURI_LOG_W(tag, fmt, ...) ((void)0)
#define FURI_LOG_I(tag, fmt, ...) ((void)0)
#define FURI_LOG_D(tag, fmt, ...) ((void)0)

#define RECORD_STORAGE "storage"
#define RECORD_POWER   "power"

#define EXT_PATH(path) "/ext/" path

typedef struct FuriString {
    char* data;
    size_t len;
    size_t cap;
} FuriString;

#define FURI_STRING_FAILURE ((size_t) - 1)

FuriString* furi_string_alloc(void);
FuriString* furi_string_alloc_printf(const char* fmt, ...);
void furi_string_free(FuriString* str);
void furi_string_set(FuriString* str, const char* cstr);
void furi_string_printf(FuriString* str, const char* fmt, ...);
void furi_string_push_back(FuriString* str, char c);
size_t furi_string_size(const FuriString* str);
const char* furi_string_get_cstr(const FuriString* str);
size_t furi_string_search_str(const FuriString* str, const char* needle, size_t pos);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

size_t memmgr_get_free_heap(void);
size_t memmgr_heap_get_max_free_block(void);

typedef struct {
    int dummy;
} GpioPin;

extern const GpioPin gpio_ibutton;
extern const GpioPin gpio_speaker;

bool furi_hal_power_is_otg_enabled(void);
bool furi_hal_speaker_acquire(uint32_t timeout);
bool furi_hal_speaker_is_mine(void);
void furi_hal_speaker_release(void);

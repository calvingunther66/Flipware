#pragma once
// Minimal FuriString stub for host tests that only need furi_string_alloc/printf/get_cstr/free
// without requiring the lib/mlib submodule.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    char buf[128];
} FuriString;

static inline FuriString* furi_string_alloc(void) {
    return (FuriString*)calloc(1, sizeof(FuriString));
}

static inline void furi_string_free(FuriString* str) {
    free(str);
}

static inline void furi_string_printf(FuriString* str, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(str->buf, sizeof(str->buf), fmt, args);
    va_end(args);
}

static inline const char* furi_string_get_cstr(const FuriString* str) {
    return str->buf;
}

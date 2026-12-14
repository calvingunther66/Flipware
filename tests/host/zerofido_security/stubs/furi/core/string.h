#pragma once

#include <stddef.h>

typedef struct FuriString {
    char buf[128];
} FuriString;

FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* str);
void furi_string_set(FuriString* str, const char* cstr);
const char* furi_string_get_cstr(const FuriString* str);

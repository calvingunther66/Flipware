#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct FuriString {
    char buf[64];
} FuriString;

FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* s);
const char* furi_string_get_cstr(const FuriString* s);
void furi_string_set_str(FuriString* s, const char* str);

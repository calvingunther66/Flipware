#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct FuriString FuriString;

FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* str);
const char* furi_string_get_cstr(const FuriString* str);
void furi_string_printf(FuriString* str, const char* fmt, ...);
void furi_string_cat_printf(FuriString* str, const char* fmt, ...);

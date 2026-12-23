#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)   ((void)(x))
#define COUNT_OF(x) (sizeof(x) / sizeof((x)[0]))

#define furi_check(expr)                                                                   \
    do {                                                                                   \
        if(!(expr)) {                                                                      \
            fprintf(stderr, "furi_check failed: %s (%s:%d)\n", #expr, __FILE__, __LINE__); \
            abort();                                                                       \
        }                                                                                  \
    } while(0)

typedef struct FuriString {
    char* data;
} FuriString;

FuriString* furi_string_alloc(void);
const char* furi_string_get_cstr(const FuriString* str);
void furi_string_free(FuriString* str);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

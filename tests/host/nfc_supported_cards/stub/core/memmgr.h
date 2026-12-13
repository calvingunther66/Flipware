#pragma once
#include <stdlib.h>
#include <stddef.h>
#define malloc(size) calloc(1, (size))

size_t memmgr_get_free_heap(void);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);

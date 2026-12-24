#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define malloc(size) calloc(1, (size))

size_t memmgr_get_free_heap(void);
size_t memmgr_heap_get_max_free_block(void);
int32_t furi_kernel_lock(void);
int32_t furi_kernel_unlock(void);

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Minimum largest contiguous block headroom beyond the app stack (covers the
// FuriThread / FreeRTOS TCB and thread name allocations).
#define LOADER_APP_BLOCK_MARGIN (512U)

// Minimum total free heap headroom beyond the app stack so an app can perform
// its startup allocations instead of rebooting inside malloc().
#define LOADER_APP_HEAP_MARGIN (2048U)

// Extra contiguous and total headroom required before mapping ELF relocations,
// trampolines, and debug metadata.
#define LOADER_APP_MAP_MARGIN (1024U)

static inline bool loader_mem_fits(
    size_t free_heap,
    size_t max_free_block,
    size_t stack_size,
    size_t extra_margin) {
    if(extra_margin > SIZE_MAX - LOADER_APP_HEAP_MARGIN) return false;
    const size_t heap_need = LOADER_APP_HEAP_MARGIN + extra_margin;
    if(stack_size > SIZE_MAX - heap_need) return false;

    const size_t block_need = stack_size + LOADER_APP_BLOCK_MARGIN + extra_margin;
    const size_t total_need = stack_size + heap_need;
    return (max_free_block >= block_need) && (free_heap >= total_need);
}

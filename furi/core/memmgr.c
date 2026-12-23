#include "memmgr.h"
#include <string.h>
#include <stdint.h>
#include <furi_hal_memory.h>
#include <FreeRTOS.h>

extern void* pvPortMalloc(size_t xSize);
extern void vPortFree(void* pv);
extern size_t xPortGetFreeHeapSize(void);
extern size_t xPortGetTotalHeapSize(void);
extern size_t xPortGetMinimumEverFreeHeapSize(void);

void* malloc(size_t size) {
    return pvPortMalloc(size);
}

void free(void* ptr) {
    vPortFree(ptr);
}

// Defined in memmgr_heap.c, not part of the public API.
size_t memmgr_heap_get_usable_size(const void* pv);

void* realloc(void* ptr, size_t size) {
    if(size == 0) {
        vPortFree(ptr);
        return NULL;
    }

    if(ptr == NULL) {
        return pvPortMalloc(size);
    }

    const size_t old_size = memmgr_heap_get_usable_size(ptr);

    // Keep the block when the new size fits and doesn't waste more than half
    // of it: no new allocation, no copy, and no transient old + new peak.
    if(size <= old_size && size >= old_size / 2) {
        return ptr;
    }

    void* p = pvPortMalloc(size);
    // Copy only what the old block holds (copying `size` bytes over-read it).
    memcpy(p, ptr, size < old_size ? size : old_size);
    vPortFree(ptr);

    return p;
}

void* calloc(size_t count, size_t size) {
    // count * size must not wrap around into a small allocation.
    furi_check(size == 0 || count <= SIZE_MAX / size, "calloc overflow");
    return pvPortMalloc(count * size);
}

char* strdup(const char* s) {
    // arg s marked as non-null, so we need hack to check for NULL
    furi_check(((uint32_t)s << 2) != 0);

    size_t siz = strlen(s) + 1;
    char* y = pvPortMalloc(siz);
    memcpy(y, s, siz);

    return y;
}

size_t memmgr_get_free_heap(void) {
    return xPortGetFreeHeapSize();
}

size_t memmgr_get_total_heap(void) {
    return configTOTAL_HEAP_SIZE;
}

size_t memmgr_get_minimum_free_heap(void) {
    return xPortGetMinimumEverFreeHeapSize();
}

void* __wrap__malloc_r(struct _reent* r, size_t size) {
    UNUSED(r);
    return pvPortMalloc(size);
}

void __wrap__free_r(struct _reent* r, void* ptr) {
    UNUSED(r);
    vPortFree(ptr);
}

void* __wrap__calloc_r(struct _reent* r, size_t count, size_t size) {
    UNUSED(r);
    return calloc(count, size);
}

void* __wrap__realloc_r(struct _reent* r, void* ptr, size_t size) {
    UNUSED(r);
    return realloc(ptr, size);
}

void* memmgr_alloc_from_pool(size_t size) {
    void* p = furi_hal_memory_alloc(size);
    if(p == NULL) p = malloc(size);

    return p;
}

size_t memmgr_pool_get_free(void) {
    return furi_hal_memory_get_free();
}

size_t memmgr_pool_get_max_block(void) {
    return furi_hal_memory_max_pool_block();
}

void* aligned_malloc(size_t size, size_t alignment) {
    if(alignment == 0 || (alignment & (alignment - 1)) != 0) {
        return NULL;
    }
    if(alignment - 1 > SIZE_MAX - sizeof(void*)) {
        return NULL;
    }
    size_t offset = alignment - 1 + sizeof(void*);
    if(size > SIZE_MAX - offset) {
        return NULL;
    }
    void* p1 = malloc(size + offset); // original block
    if(p1 == NULL) {
        return NULL;
    }
    void** p2 = (void**)(((size_t)(p1) + offset) & ~(alignment - 1)); // aligned block
    p2[-1] = p1;
    return p2;
}

void aligned_free(void* p) {
    if(p) {
        free(((void**)p)[-1]);
    }
}

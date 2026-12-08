#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "loader_mem.h"

typedef struct {
    size_t free_heap;
    size_t max_free_block;
    size_t asset_pack_bytes;
    bool unloaded_asset_packs;
    int unload_calls;
    int reload_calls;
} FakeLoaderHeap;

static bool fake_try_launch(FakeLoaderHeap* h, size_t stack_size, size_t extra_margin) {
    if(loader_mem_fits(h->free_heap, h->max_free_block, stack_size, extra_margin)) {
        return true;
    }

    if(!h->unloaded_asset_packs) {
        h->unloaded_asset_packs = true;
        h->unload_calls++;
        h->free_heap += h->asset_pack_bytes;
        h->max_free_block += h->asset_pack_bytes;
        if(loader_mem_fits(h->free_heap, h->max_free_block, stack_size, extra_margin)) {
            return true;
        }
    }

    if(h->unloaded_asset_packs) {
        h->unloaded_asset_packs = false;
        h->reload_calls++;
        h->free_heap -= h->asset_pack_bytes;
        h->max_free_block -= h->asset_pack_bytes;
    }
    return false;
}

static void test_fits_headroom_and_fragmentation(void) {
    const size_t stack = 3072U;

    /* Healthy heap satisfies both launch and pre-map headroom checks. */
    assert(loader_mem_fits(32768U, 16384U, stack, 0));
    assert(loader_mem_fits(32768U, 16384U, stack, LOADER_APP_MAP_MARGIN));

    /* Exact boundary for launch. */
    assert(loader_mem_fits(
        stack + LOADER_APP_HEAP_MARGIN, stack + LOADER_APP_BLOCK_MARGIN, stack, 0));

    /* Fragmented heap: high total free heap, largest block too small for stack + TCB margin. */
    assert(!loader_mem_fits(65536U, stack + LOADER_APP_BLOCK_MARGIN - 1U, stack, 0));

    /* Exhausted total heap: largest contiguous block fits stack+512, total < stack+2048. */
    assert(!loader_mem_fits(stack + LOADER_APP_HEAP_MARGIN - 1U, stack + 1024U, stack, 0));

    /* Pre-map headroom requires LOADER_APP_MAP_MARGIN above normal margins. */
    assert(!loader_mem_fits(
        stack + LOADER_APP_HEAP_MARGIN + LOADER_APP_MAP_MARGIN - 1U,
        stack + LOADER_APP_BLOCK_MARGIN + LOADER_APP_MAP_MARGIN,
        stack,
        LOADER_APP_MAP_MARGIN));
    assert(!loader_mem_fits(
        stack + LOADER_APP_HEAP_MARGIN + LOADER_APP_MAP_MARGIN,
        stack + LOADER_APP_BLOCK_MARGIN + LOADER_APP_MAP_MARGIN - 1U,
        stack,
        LOADER_APP_MAP_MARGIN));

    /* Overflow safety on extreme sizes. */
    assert(!loader_mem_fits(SIZE_MAX, SIZE_MAX, SIZE_MAX, 0));
    assert(!loader_mem_fits(SIZE_MAX, SIZE_MAX, 1024U, SIZE_MAX));
}

static void test_asset_pack_unload_retry_and_restore(void) {
    /* Case 1: Unloading asset packs frees enough heap to launch cleanly. */
    FakeLoaderHeap recover = {
        .free_heap = 4096U,
        .max_free_block = 3200U,
        .asset_pack_bytes = 8192U,
    };
    assert(fake_try_launch(&recover, 3072U, LOADER_APP_MAP_MARGIN));
    assert(recover.unloaded_asset_packs);
    assert(recover.unload_calls == 1);
    assert(recover.reload_calls == 0);

    /* Case 2: Even after unloading packs, memory stays insufficient -> restore packs & fail cleanly. */
    FakeLoaderHeap oom = {
        .free_heap = 3500U,
        .max_free_block = 2000U,
        .asset_pack_bytes = 1024U,
    };
    assert(!fake_try_launch(&oom, 3072U, 0));
    assert(!oom.unloaded_asset_packs);
    assert(oom.unload_calls == 1);
    assert(oom.reload_calls == 1);
    assert(oom.free_heap == 3500U);
    assert(oom.max_free_block == 2000U);
}

int main(void) {
    test_fits_headroom_and_fragmentation();
    test_asset_pack_unload_retry_and_restore();
    puts("loader_mem host tests passed");
    return 0;
}

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "module_slot_i.h"

static void test_header_validation(void) {
    const uint32_t build_id = 0xCAFEBABEU;
    const uint32_t cap = 36U * 1024U;

    ModuleSlotHeader valid = {
        .magic = MODULE_SLOT_MAGIC,
        .abi_version = MODULE_SLOT_ABI_VERSION,
        .slot_id = ModuleSlotIdLfRfid,
        .image_size = sizeof(ModuleSlotHeader) + 3U * sizeof(struct sym_entry) + 128U,
        .payload_crc32 = 0x12345678U,
        .fw_build_id = build_id,
        .symbol_count = 3U,
    };

    assert(module_slot_header_is_valid(&valid, ModuleSlotIdLfRfid, build_id, cap));
    assert(module_slot_header_is_valid(&valid, ModuleSlotIdNone, build_id, cap));
    assert(!module_slot_header_is_valid(NULL, ModuleSlotIdLfRfid, build_id, cap));

    ModuleSlotHeader bad = valid;
    bad.magic = 0xDEADBEEFU;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    bad = valid;
    bad.abi_version = MODULE_SLOT_ABI_VERSION + 1U;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    bad = valid;
    bad.slot_id = ModuleSlotIdNone;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    bad = valid;
    bad.fw_build_id = build_id ^ 1U;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    bad = valid;
    bad.symbol_count = 0U;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    /* Truncated image smaller than header + symbol table */
    bad = valid;
    bad.image_size = sizeof(ModuleSlotHeader) + 3U * sizeof(struct sym_entry) - 1U;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    /* Image exceeds slot capacity */
    bad = valid;
    bad.image_size = cap + 1U;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));

    /* Overflow attempt in symbol_count * sizeof(sym_entry) */
    bad = valid;
    bad.symbol_count = 0x40000001U;
    assert(!module_slot_header_is_valid(&bad, ModuleSlotIdLfRfid, build_id, cap));
}

static void test_symbol_binary_search(void) {
    const struct sym_entry entries[] = {
        {.hash = 0x00000010U, .address = 0x080CE101U},
        {.hash = 0x12345678U, .address = 0x080CE201U},
        {.hash = 0x80000000U, .address = 0x080CE301U},
        {.hash = 0xFFFFFFFEU, .address = 0x080CE401U},
    };
    const uint32_t count = (uint32_t)(sizeof(entries) / sizeof(entries[0]));
    Elf32_Addr addr = 0;

    for(uint32_t i = 0; i < count; i++) {
        addr = 0;
        assert(module_slot_find_symbol(entries, count, entries[i].hash, &addr));
        assert(addr == entries[i].address);
    }

    assert(!module_slot_find_symbol(entries, count, 0x00000001U, &addr));
    assert(!module_slot_find_symbol(entries, count, 0x12345679U, &addr));
    assert(!module_slot_find_symbol(entries, count, 0xFFFFFFFFU, &addr));
    assert(!module_slot_find_symbol(entries, 0U, 0x00000010U, &addr));
    assert(!module_slot_find_symbol(NULL, count, 0x00000010U, &addr));
    assert(!module_slot_find_symbol(entries, count, 0x00000010U, NULL));
}

static void test_slot_markers(void) {
    assert(!MODULE_SLOT_IS_MARKER(0U));
    assert(MODULE_SLOT_IS_MARKER(MODULE_SLOT_MARKER(ModuleSlotIdLfRfid)));
    assert(!MODULE_SLOT_IS_MARKER(MODULE_SLOT_MARKER(ModuleSlotIdCount)));
    assert(!MODULE_SLOT_IS_MARKER(0x08000101U));
    assert(!MODULE_SLOT_IS_MARKER(0x20000001U));
}

int main(void) {
    test_header_validation();
    test_symbol_binary_search();
    test_slot_markers();
    printf("module_slot ABI host tests: OK\n");
    return 0;
}

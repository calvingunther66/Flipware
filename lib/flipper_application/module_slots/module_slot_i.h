#pragma once

#include "../api_hashtable/api_hashtable.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Magic value "FLSL" (little-endian 0x4C534C46) */
#define MODULE_SLOT_MAGIC (0x4C534C46UL)

/** Slot binary ABI version */
#define MODULE_SLOT_ABI_VERSION (1U)

/** Logical module slot identifiers */
typedef enum {
    ModuleSlotIdNone = 0,
    ModuleSlotIdLfRfid = 1,
    ModuleSlotIdCount,
} ModuleSlotId;

/** Sentinel encoding inside firmware_api_table for slotted symbols.
 *  Values in (0, ModuleSlotIdCount) cannot be valid STM32 Flash/RAM addresses. */
#define MODULE_SLOT_MARKER(slot_id) ((uint32_t)(slot_id))
#define MODULE_SLOT_IS_MARKER(addr) \
    (((addr) > 0U) && ((addr) < (uint32_t)ModuleSlotIdCount))

/** Fixed-layout header stored at the start of flash slot (and .slot file) */
typedef struct {
    uint32_t magic;
    uint16_t abi_version;
    uint16_t slot_id;
    uint32_t image_size;
    uint32_t payload_crc32;
    uint32_t fw_build_id;
    uint32_t symbol_count;
} ModuleSlotHeader;

_Static_assert(sizeof(ModuleSlotHeader) == 24, "ModuleSlotHeader size must be 24 bytes");

/**
 * @brief Validate a ModuleSlotHeader against expected slot ID, build ID, and capacity.
 */
bool module_slot_header_is_valid(
    const ModuleSlotHeader* hdr,
    ModuleSlotId expected_slot,
    uint32_t expected_fw_build_id,
    uint32_t max_size);

/**
 * @brief Binary search a sorted sym_entry table in a module slot.
 */
bool module_slot_find_symbol(
    const struct sym_entry* entries,
    uint32_t count,
    uint32_t hash,
    Elf32_Addr* address);

/**
 * @brief Ensure the given module slot is resident in internal flash and resolve a symbol hash.
 *
 * If the slot already holds the matching slot_id, fw_build_id, and CRC32, returns
 * immediately without touching SD or flash. Otherwise loads and validates the .slot
 * file from SD, programs flash power-loss-safely (payload pages first, header page
 * last with atomic dword-0 commit), flushes caches, and resolves the symbol.
 */
bool module_slot_resolve(
    ModuleSlotId slot_id,
    uint32_t hash,
    Elf32_Addr* address,
    const void* api_table_begin,
    const void* api_table_end);

#ifdef __cplusplus
}
#endif

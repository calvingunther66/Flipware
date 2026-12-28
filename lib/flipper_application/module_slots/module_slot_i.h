#pragma once

#include "../api_hashtable/api_hashtable.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Magic value "FLSL" (little-endian 0x4C534C46) */
#define MODULE_SLOT_MAGIC (0x4C534C46UL)

/** Slot binary ABI version */
#define MODULE_SLOT_ABI_VERSION (2U)

/** Resident RAM set aside for the .data and .bss of the library in each slot. The slot
 *  linker script places both sections in `module_slot_ram`. */
#define MODULE_SLOT_RAM_SIZE (64U)

/** Logical module slot identifiers */
typedef enum {
    ModuleSlotIdNone = 0,
    ModuleSlotIdLfRfid = 1,
    ModuleSlotIdNfc = 2,
    ModuleSlotIdSubGhz = 3,
    ModuleSlotIdCount,
} ModuleSlotId;

/** Sentinel encoding inside firmware_api_table for slotted symbols.
 *  Values in (0, ModuleSlotIdCount) cannot be valid STM32 Flash/RAM addresses. */
#define MODULE_SLOT_MARKER(slot_id)     ((uint32_t)(slot_id))
#define MODULE_SLOT_IS_MARKER(addr) (((addr) > 0U) && ((addr) < (uint32_t)ModuleSlotIdCount))

/** Number of times each library was programmed into the slot, plus a check value.
 *  One of these fits a flash double word, the smallest unit that can be programmed. */
typedef struct {
    uint16_t loads[ModuleSlotIdCount - 1]; /**< Indexed by slot_id - 1 */
    uint16_t check;
} ModuleSlotWear;

_Static_assert(sizeof(ModuleSlotWear) == 8, "ModuleSlotWear must be one flash double word");

/** Fixed-layout header stored at the start of flash slot (and .slot file) */
typedef struct {
    /* Double word 0: programmed last, so a slot without it is empty */
    uint32_t magic;
    uint16_t abi_version;
    uint16_t slot_id;
    /* Double word 1 */
    uint32_t image_size;
    uint32_t payload_crc32; /**< CRC-32 of everything from `fw_build_id` to the end */
    /* Double word 2: erased (0xFF) in the file, filled in when the image is programmed */
    ModuleSlotWear wear;
    /* Covered by payload_crc32 from here on */
    uint32_t fw_build_id;
    uint32_t symbol_count;
    uint32_t load_address; /**< Where the image was linked to run */
    uint32_t ram_address; /**< Where its .data and .bss are */
    uint32_t data_offset; /**< Offset of the .data initializers in the image */
    uint16_t data_size;
    uint16_t bss_size;
} ModuleSlotHeader;

_Static_assert(sizeof(ModuleSlotHeader) == 48, "ModuleSlotHeader size must be 48 bytes");

#define MODULE_SLOT_CRC_START (offsetof(ModuleSlotHeader, fw_build_id))

/** Why a library could not be made resident */
typedef enum {
    ModuleSlotErrorNone = 0,
    ModuleSlotErrorNoFile, /**< No image on the SD card (or no SD card) */
    ModuleSlotErrorBadFile, /**< Image is damaged or belongs to another firmware build */
    ModuleSlotErrorInUse, /**< Another library is in the slot and running */
    ModuleSlotErrorWorn, /**< The flash pages reached their rated erase cycles */
    ModuleSlotErrorFlash, /**< Flash did not hold what was written */
} ModuleSlotError;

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

/** Fill in the check value of a wear record */
void module_slot_wear_seal(ModuleSlotWear* wear);

/** Check a wear record that was read back from flash */
bool module_slot_wear_is_valid(const ModuleSlotWear* wear);

/** Number of loads of all libraries together */
uint32_t module_slot_wear_total(const ModuleSlotWear* wear);

/**
 * @brief Create the lock. Called at startup, so that it does not stay behind in the middle
 * of the heap when the first app that needs a slot closes.
 */
void module_slot_init(void);

/**
 * @brief Ensure the library is resident in internal flash and resolve a symbol hash.
 *
 * Returns immediately when the library is already there and was checked since boot.
 * Otherwise loads the .slot file from SD, unless another library is in use. On failure
 * the reason is kept for module_slot_get_error().
 */
bool module_slot_resolve(
    ModuleSlotId slot_id,
    uint32_t hash,
    Elf32_Addr* address,
    const void* api_table_begin,
    const void* api_table_end);

/** Which slot an address returned by the resolver points into, as a bit. 0 for none. */
uint8_t module_slot_of_address(Elf32_Addr address);

/**
 * @brief Keep the libraries in these slots in place until module_slot_release().
 *
 * Every ELF file that links to a slotted library holds its slot while it is loaded. The
 * first holder also gets the library's .data and .bss set to their initial values.
 */
void module_slot_acquire(uint8_t slot_bits);
void module_slot_release(uint8_t slot_bits);

/** Forget the last error. Called when an ELF file starts to load. */
void module_slot_clear_error(void);

/** Why the last load failed: a title and a text for the user. False if none did. */
bool module_slot_get_error(const char** title, const char** text);

#ifdef __cplusplus
}
#endif

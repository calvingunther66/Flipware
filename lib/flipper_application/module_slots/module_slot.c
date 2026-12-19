#include "module_slot_i.h"

#include <stddef.h>
#include <string.h>

bool module_slot_header_is_valid(
    const ModuleSlotHeader* hdr,
    ModuleSlotId expected_slot,
    uint32_t expected_fw_build_id,
    uint32_t max_size) {
    if(!hdr) return false;
    if(hdr->magic != MODULE_SLOT_MAGIC) return false;
    if(hdr->abi_version != MODULE_SLOT_ABI_VERSION) return false;
    if(expected_slot != ModuleSlotIdNone && hdr->slot_id != (uint16_t)expected_slot) return false;
    if(hdr->fw_build_id != expected_fw_build_id) return false;
    if(hdr->symbol_count == 0U) return false;

    uint64_t min_size =
        (uint64_t)sizeof(ModuleSlotHeader) + (uint64_t)hdr->symbol_count * sizeof(struct sym_entry);
    if((uint64_t)hdr->image_size < min_size || hdr->image_size > max_size) return false;
    return true;
}

bool module_slot_find_symbol(
    const struct sym_entry* entries,
    uint32_t count,
    uint32_t hash,
    Elf32_Addr* address) {
    if(!entries || !address || count == 0U) return false;

    uint32_t lo = 0;
    uint32_t hi = count;
    while(lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        uint32_t mid_hash = entries[mid].hash;
        if(mid_hash < hash) {
            lo = mid + 1U;
        } else if(mid_hash > hash) {
            hi = mid;
        } else {
            *address = entries[mid].address;
            return true;
        }
    }
    return false;
}

#if !defined(FURI_RAM_EXEC) && !defined(MODULE_SLOT_HOST_TEST)

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_flash.h>
#include <furi_hal_flash_i.h>
#include <gui/gui.h>
#include <gui/canvas.h>
#include <storage/storage.h>
#include <toolbox/crc32_calc.h>

#define TAG "ModuleSlot"

#define MODULE_SLOT_DIR EXT_PATH("apps_data/slots")

typedef struct {
    ModuleSlotId id;
    const char* filename;
    const char* label;
} ModuleSlotDescriptor;

static const ModuleSlotDescriptor module_slot_descriptors[] = {
    [ModuleSlotIdLfRfid] =
        {
            .id = ModuleSlotIdLfRfid,
            .filename = MODULE_SLOT_DIR "/lfrfid.slot",
            .label = "125 kHz RFID",
        },
};

static FuriMutex* module_slot_mutex = NULL;
static ModuleSlotId module_slot_verified_id = ModuleSlotIdNone;
static uint32_t module_slot_verified_build_id = 0;

static void module_slot_lock(void) {
    if(!module_slot_mutex) {
        FuriMutex* candidate = furi_mutex_alloc(FuriMutexTypeNormal);
        furi_kernel_lock();
        if(!module_slot_mutex) {
            module_slot_mutex = candidate;
            candidate = NULL;
        }
        furi_kernel_unlock();
        if(candidate) {
            furi_mutex_free(candidate);
        }
    }
    furi_check(furi_mutex_acquire(module_slot_mutex, FuriWaitForever) == FuriStatusOk);
}

static void module_slot_unlock(void) {
    furi_check(furi_mutex_release(module_slot_mutex) == FuriStatusOk);
}

static const ModuleSlotDescriptor* module_slot_get_descriptor(ModuleSlotId slot_id) {
    if(slot_id <= ModuleSlotIdNone || slot_id >= ModuleSlotIdCount) return NULL;
    return &module_slot_descriptors[slot_id];
}

static uint32_t module_slot_fw_build_id(const void* api_table_begin, const void* api_table_end) {
    static uint32_t cached_build_id = 0;
    static bool has_cached_build_id = false;
    if(!has_cached_build_id && api_table_begin && api_table_end &&
       api_table_end > api_table_begin) {
        size_t len = (size_t)((const uint8_t*)api_table_end - (const uint8_t*)api_table_begin);
        cached_build_id = crc32_calc_buffer(0, api_table_begin, len);
        has_cached_build_id = true;
    }
    return cached_build_id;
}

static bool module_slot_flash_matches(
    size_t slot_base,
    size_t slot_max_size,
    ModuleSlotId slot_id,
    uint32_t fw_build_id) {
    const ModuleSlotHeader* hdr = (const ModuleSlotHeader*)slot_base;
    if(!module_slot_header_is_valid(hdr, slot_id, fw_build_id, (uint32_t)slot_max_size)) {
        return false;
    }
    const uint8_t* payload = (const uint8_t*)(slot_base + sizeof(ModuleSlotHeader));
    size_t payload_len = hdr->image_size - sizeof(ModuleSlotHeader);
    return crc32_calc_buffer(0, payload, payload_len) == hdr->payload_crc32;
}

static bool module_slot_verify_file_crc(
    File* file,
    const ModuleSlotHeader* file_hdr,
    uint8_t* scratch,
    size_t scratch_size) {
    if(!storage_file_seek(file, sizeof(ModuleSlotHeader), true)) return false;

    uint32_t remaining = file_hdr->image_size - (uint32_t)sizeof(ModuleSlotHeader);
    uint32_t crc = 0;
    while(remaining > 0U) {
        size_t chunk = MIN((size_t)remaining, scratch_size);
        if(storage_file_read(file, scratch, chunk) != chunk) {
            return false;
        }
        crc = crc32_calc_buffer(crc, scratch, chunk);
        remaining -= (uint32_t)chunk;
    }
    return crc == file_hdr->payload_crc32;
}

/* Program a buffer with regular double-word writes.
 *
 * Do NOT use furi_hal_flash_program_page() here. It programs in the flash
 * controller's fast (row) mode, which is only safe from code running in SRAM
 * with every interrupt masked (ST's HAL puts FLASH_Program_Fast() in RAM and
 * calls __disable_irq()). The updater meets that because it is a RAM build
 * (FURI_RAM_EXEC). This loader runs from internal flash while BLE and the rest
 * of the system keep running, so instruction fetches and higher-priority
 * interrupts hit the flash in the middle of a fast-program row. QEMU does not
 * model that; real STM32WB55 silicon faults (seen as a BusFault while the
 * "Loading ... library" banner was up).
 *
 * furi_hal_flash_write_dword() takes the CPU2 flash semaphore per double word
 * and is the path upstream has long used from flash-resident code with BLE on.
 * Double words that are all 0xFF are skipped: the page was just erased. */
static void module_slot_program_dwords(size_t address, const uint8_t* data, size_t len) {
    furi_check((address % sizeof(uint64_t)) == 0U);
    furi_check((len % sizeof(uint64_t)) == 0U);
    for(size_t off = 0; off < len; off += sizeof(uint64_t)) {
        uint64_t dword = 0;
        memcpy(&dword, data + off, sizeof(dword));
        if(dword == UINT64_MAX) continue;
        furi_hal_flash_write_dword(address + off, dword);
    }
}

static bool module_slot_program_from_file(
    File* file,
    const ModuleSlotHeader* file_hdr,
    size_t slot_base,
    uint8_t* page_buf,
    size_t page_size) {
    int16_t first_page = furi_hal_flash_get_page_number(slot_base);
    furi_check(first_page >= 0);
    furi_check((page_size % sizeof(uint64_t)) == 0U);

    const size_t pages_needed = (file_hdr->image_size + page_size - 1U) / page_size;
    furi_check(pages_needed >= 1U && pages_needed <= FURI_HAL_FLASH_MODULE_SLOT_PAGES);

    /* Power-loss step 1: erase page 0 first so magic becomes 0xFFFFFFFF immediately */
    furi_hal_flash_erase((uint8_t)first_page);

    /* Power-loss step 2: erase and program payload pages 1..N-1 before page 0 header */
    for(size_t p = 1U; p < pages_needed; p++) {
        size_t offset = p * page_size;
        size_t chunk = MIN(page_size, (size_t)file_hdr->image_size - offset);
        memset(page_buf, 0xFF, page_size);
        if(!storage_file_seek(file, offset, true) ||
           storage_file_read(file, page_buf, chunk) != chunk) {
            return false;
        }
        furi_hal_flash_erase((uint8_t)(first_page + p));
        size_t padded_len = (chunk + 7U) & ~((size_t)7U);
        module_slot_program_dwords(slot_base + offset, page_buf, padded_len);
    }

    /* Power-loss step 3: program page 0 bytes [8..end), keeping dword 0 (magic/abi/slot) erased */
    size_t page0_len = MIN(page_size, (size_t)file_hdr->image_size);
    memset(page_buf, 0xFF, page_size);
    if(!storage_file_seek(file, 0, true) ||
       storage_file_read(file, page_buf, page0_len) != page0_len) {
        return false;
    }

    size_t padded_len = (page0_len + 7U) & ~((size_t)7U);
    if(padded_len > sizeof(uint64_t)) {
        module_slot_program_dwords(
            slot_base + sizeof(uint64_t),
            page_buf + sizeof(uint64_t),
            padded_len - sizeof(uint64_t));
    }

    furi_hal_flash_flush_cache();

    /* Power-loss step 4: atomically commit dword 0 (magic, abi_version, slot_id) last */
    uint64_t header_dword0 = 0;
    memcpy(&header_dword0, page_buf, sizeof(header_dword0));
    furi_hal_flash_write_dword(slot_base, header_dword0);

    furi_hal_flash_flush_cache();
    return true;
}

static void module_slot_show_loading_banner(Gui** out_gui, const char* label) {
    *out_gui = NULL;
    if(!furi_record_exists(RECORD_GUI)) return;

    Gui* gui = furi_record_open(RECORD_GUI);
    Canvas* canvas = gui_direct_draw_acquire(gui);
    char line[40];
    snprintf(line, sizeof(line), "Loading %s library...", label);

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 64, 32, AlignCenter, AlignCenter, line);
    canvas_commit(canvas);
    *out_gui = gui;
}

static void module_slot_hide_loading_banner(Gui* gui) {
    if(!gui) return;
    gui_direct_draw_release(gui);
    furi_record_close(RECORD_GUI);
}

static bool module_slot_ensure_loaded(
    ModuleSlotId slot_id,
    const void* api_table_begin,
    const void* api_table_end) {
    const ModuleSlotDescriptor* desc = module_slot_get_descriptor(slot_id);
    if(!desc) return false;

    const uint32_t fw_build_id = module_slot_fw_build_id(api_table_begin, api_table_end);
    if(module_slot_verified_id == slot_id && module_slot_verified_build_id == fw_build_id) {
        return true;
    }

    const size_t slot_base = furi_hal_flash_get_module_slot_start();
    const size_t slot_max_size = furi_hal_flash_get_module_slot_size();
    const size_t page_size = furi_hal_flash_get_page_size();

    if(module_slot_flash_matches(slot_base, slot_max_size, slot_id, fw_build_id)) {
        module_slot_verified_id = slot_id;
        module_slot_verified_build_id = fw_build_id;
        return true;
    }

    uint32_t start_tick = furi_get_tick();
    module_slot_verified_id = ModuleSlotIdNone;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    uint8_t* page_buf = malloc(page_size);
    Gui* gui = NULL;
    bool loaded = false;

    do {
        if(!page_buf) {
            FURI_LOG_E(TAG, "Out of memory allocating %zuB slot buffer", page_size);
            break;
        }
        if(!storage_file_open(file, desc->filename, FSAM_READ, FSOM_OPEN_EXISTING)) {
            FURI_LOG_E(TAG, "Failed to open slot image %s", desc->filename);
            break;
        }

        ModuleSlotHeader file_hdr;
        if(storage_file_read(file, &file_hdr, sizeof(file_hdr)) != sizeof(file_hdr)) {
            FURI_LOG_E(TAG, "Short read reading header from %s", desc->filename);
            break;
        }
        if(storage_file_size(file) != file_hdr.image_size ||
           !module_slot_header_is_valid(
               &file_hdr, slot_id, fw_build_id, (uint32_t)slot_max_size)) {
            FURI_LOG_E(
                TAG,
                "Invalid or mismatched slot %s (magic=%08lX abi=%u id=%u build=%08lX vs %08lX size=%lu)",
                desc->filename,
                (unsigned long)file_hdr.magic,
                (unsigned)file_hdr.abi_version,
                (unsigned)file_hdr.slot_id,
                (unsigned long)file_hdr.fw_build_id,
                (unsigned long)fw_build_id,
                (unsigned long)file_hdr.image_size);
            break;
        }

        if(!module_slot_verify_file_crc(file, &file_hdr, page_buf, page_size)) {
            FURI_LOG_E(TAG, "Slot file %s failed CRC32 check", desc->filename);
            break;
        }

        module_slot_show_loading_banner(&gui, desc->label);

        if(!module_slot_program_from_file(file, &file_hdr, slot_base, page_buf, page_size)) {
            FURI_LOG_E(TAG, "Failed programming slot %s to flash", desc->filename);
            break;
        }

        if(!module_slot_flash_matches(slot_base, slot_max_size, slot_id, fw_build_id)) {
            FURI_LOG_E(TAG, "Flash slot verification failed after programming");
            break;
        }

        module_slot_verified_id = slot_id;
        module_slot_verified_build_id = fw_build_id;
        loaded = true;

        FURI_LOG_I(
            TAG,
            "Loaded %s slot (%lu B, %lu syms) in %lums",
            desc->label,
            (unsigned long)file_hdr.image_size,
            (unsigned long)file_hdr.symbol_count,
            (unsigned long)(furi_get_tick() - start_tick));
    } while(false);

    module_slot_hide_loading_banner(gui);
    free(page_buf);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return loaded;
}

bool module_slot_resolve(
    ModuleSlotId slot_id,
    uint32_t hash,
    Elf32_Addr* address,
    const void* api_table_begin,
    const void* api_table_end) {
    if(!address) return false;

    module_slot_lock();
    bool ok = module_slot_ensure_loaded(slot_id, api_table_begin, api_table_end);
    if(ok) {
        const size_t slot_base = furi_hal_flash_get_module_slot_start();
        const ModuleSlotHeader* hdr = (const ModuleSlotHeader*)slot_base;
        const struct sym_entry* entries =
            (const struct sym_entry*)(slot_base + sizeof(ModuleSlotHeader));
        ok = module_slot_find_symbol(entries, hdr->symbol_count, hash, address);
    }
    module_slot_unlock();
    return ok;
}

#else

bool module_slot_resolve(
    ModuleSlotId slot_id,
    uint32_t hash,
    Elf32_Addr* address,
    const void* api_table_begin,
    const void* api_table_end) {
    (void)slot_id;
    (void)hash;
    (void)address;
    (void)api_table_begin;
    (void)api_table_end;
    return false;
}

#endif

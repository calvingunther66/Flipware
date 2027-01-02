#include "module_slot_i.h"

#include <string.h>

#include <toolbox/crc32_calc.h>

#define MODULE_SLOT_WEAR_CHECK_XOR (0x5A17U)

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

    if((uint64_t)hdr->data_offset + hdr->data_size > hdr->image_size) return false;
    if((uint32_t)hdr->data_size + hdr->bss_size > MODULE_SLOT_RAM_SIZE) return false;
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

static uint16_t module_slot_wear_check(const ModuleSlotWear* wear) {
    return (uint16_t)crc32_calc_buffer(0, wear->loads, sizeof(wear->loads)) ^
           MODULE_SLOT_WEAR_CHECK_XOR;
}

void module_slot_wear_seal(ModuleSlotWear* wear) {
    wear->check = module_slot_wear_check(wear);
}

bool module_slot_wear_is_valid(const ModuleSlotWear* wear) {
    return wear->check == module_slot_wear_check(wear);
}

uint32_t module_slot_wear_total(const ModuleSlotWear* wear) {
    uint32_t total = 0;
    for(size_t i = 0; i < ModuleSlotIdCount - 1; i++) {
        total += wear->loads[i];
    }
    return total;
}

#ifndef FURI_RAM_EXEC

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_flash.h>
#include <furi_hal_flash_i.h>
#include <core/memmgr_heap.h>
#include <gui/gui.h>
#include <gui/canvas.h>
#include <storage/storage.h>

#define TAG "ModuleSlot"

#define MODULE_SLOT_DIR EXT_PATH("apps_data/slots")

/* With this file on the SD card the slot is still written past the rated erase cycles.
 * Every load is verified, so worn pages show up as an error and not as a crash. */
#define MODULE_SLOT_IGNORE_WEAR_PATH MODULE_SLOT_DIR "/ignore_wear"

/* The SD card is read, and the flash written, in pieces of this size */
#define MODULE_SLOT_CHUNK (512U)

/* First double word of the wear journal page. The page held other data before the
 * journal existed, so records only count after this mark. */
#define MODULE_SLOT_JOURNAL_MAGIC (0x31305257534C4C46ULL) /* "FLLSWR01" */

typedef enum {
    ModuleSlotMain,
    ModuleSlotSmall,
    ModuleSlotCount,
} ModuleSlotIndex;

typedef struct {
    size_t address;
    size_t size;
} ModuleSlotArea;

#ifndef MODULE_SLOT_AREAS
#define MODULE_SLOT_AREAS                                                               \
    {{FURI_HAL_FLASH_MODULE_SLOT_MAIN_START, FURI_HAL_FLASH_MODULE_SLOT_MAIN_SIZE},     \
     {FURI_HAL_FLASH_MODULE_SLOT_SMALL_START, FURI_HAL_FLASH_MODULE_SLOT_SMALL_SIZE}}
#endif

static const ModuleSlotArea module_slot_areas[ModuleSlotCount] = MODULE_SLOT_AREAS;

typedef struct {
    const char* filename;
    const char* label;
    ModuleSlotIndex slot;
} ModuleSlotLibrary;

static const ModuleSlotLibrary module_slot_libraries[] = {
    [ModuleSlotIdLfRfid] = {MODULE_SLOT_DIR "/lfrfid.slot", "125 kHz RFID", ModuleSlotSmall},
    [ModuleSlotIdNfc] = {MODULE_SLOT_DIR "/nfc.slot", "NFC", ModuleSlotMain},
    [ModuleSlotIdSubGhz] = {MODULE_SLOT_DIR "/subghz.slot", "Sub-GHz", ModuleSlotMain},
};

/* .data and .bss of the resident libraries. Slot images are linked against its address, and
 * module_slot.ld needs it at a multiple of 8. */
uint32_t module_slot_ram[ModuleSlotCount][MODULE_SLOT_RAM_SIZE / sizeof(uint32_t)]
    __attribute__((used, aligned(8)));

static struct {
    FuriMutex* mutex;
    struct {
        ModuleSlotId verified; /* Checked since boot: safe to run */
        uint32_t users;
    } slots[ModuleSlotCount];
    ModuleSlotId failed; /* Do not try this one again while the same ELF file loads */
    ModuleSlotError error;
    uint32_t fw_build_id;
} module_slot;

void module_slot_init(void) {
    if(!module_slot.mutex) {
        FuriMutex* candidate = furi_mutex_alloc(FuriMutexTypeNormal);
        furi_kernel_lock();
        if(!module_slot.mutex) {
            module_slot.mutex = candidate;
            candidate = NULL;
        }
        furi_kernel_unlock();
        if(candidate) {
            furi_mutex_free(candidate);
        }
    }
}

static void module_slot_lock(void) {
    module_slot_init();
    furi_check(furi_mutex_acquire(module_slot.mutex, FuriWaitForever) == FuriStatusOk);
}

static void module_slot_unlock(void) {
    furi_check(furi_mutex_release(module_slot.mutex) == FuriStatusOk);
}

/********************************** Wear journal **********************************/

/* The journal is one flash page of its own. Every load appends one ModuleSlotWear, so the
 * page is erased once in 511 loads. The slot headers hold a copy, which covers a power
 * loss between erasing the full page and writing the first record again. */

/* Reading a double word that lost power while it was programmed can raise an NMI, so
 * anything in flash that was not verified since boot is probed first. */
static bool module_slot_read_dword(size_t address, uint64_t* dword) {
    if(!furi_hal_flash_probe(address, sizeof(*dword))) return false;
    memcpy(dword, (const void*)address, sizeof(*dword));
    return true;
}

static bool module_slot_wear_is_blank(const ModuleSlotWear* wear) {
    uint64_t dword;
    memcpy(&dword, wear, sizeof(dword));
    return dword == UINT64_MAX;
}

static void module_slot_wear_merge(ModuleSlotWear* wear, uint64_t dword) {
    ModuleSlotWear record;
    memcpy(&record, &dword, sizeof(record));
    if(module_slot_wear_is_valid(&record) &&
       module_slot_wear_total(&record) >= module_slot_wear_total(wear)) {
        *wear = record;
    }
}

/* Returns the address for the next record, or 0 when the page has to be erased first */
static size_t module_slot_journal_read(ModuleSlotWear* wear) {
    memset(wear, 0, sizeof(*wear));

    /* A copy in a slot that belongs to an older firmware build still counts */
    uint64_t dword = 0;
    for(size_t i = 0; i < ModuleSlotCount; i++) {
        const size_t slot_base = module_slot_areas[i].address;
        if(module_slot_read_dword(slot_base, &dword) && (uint32_t)dword == MODULE_SLOT_MAGIC &&
           (uint16_t)(dword >> 32) == MODULE_SLOT_ABI_VERSION &&
           module_slot_read_dword(slot_base + offsetof(ModuleSlotHeader, wear), &dword)) {
            module_slot_wear_merge(wear, dword);
        }
    }

    const size_t page = furi_hal_flash_get_module_slot_journal();
    if(!module_slot_read_dword(page, &dword) || dword != MODULE_SLOT_JOURNAL_MAGIC) return 0;

    const size_t end = page + furi_hal_flash_get_page_size();
    size_t next = 0;
    for(size_t address = page + sizeof(dword); address < end; address += sizeof(dword)) {
        if(!module_slot_read_dword(address, &dword)) {
            next = 0;
        } else if(dword == UINT64_MAX) {
            if(!next) next = address;
        } else {
            next = 0;
            module_slot_wear_merge(wear, dword);
        }
    }
    return next;
}

static uint64_t module_slot_journal_append(size_t next, ModuleSlotWear* wear) {
    module_slot_wear_seal(wear);
    uint64_t dword;
    memcpy(&dword, wear, sizeof(dword));

    if(!next) {
        const size_t page = furi_hal_flash_get_module_slot_journal();
        furi_hal_flash_erase((uint8_t)furi_hal_flash_get_page_number(page));
        next = page + sizeof(dword);
        /* The mark goes in last: without it the page is erased again */
        furi_hal_flash_write_dword(next, dword);
        furi_hal_flash_write_dword(page, MODULE_SLOT_JOURNAL_MAGIC);
    } else {
        furi_hal_flash_write_dword(next, dword);
    }
    return dword;
}

/************************************* Loading *************************************/

/* Erase cycles of the most used page of a slot: the first one, every image covers it */
static uint32_t module_slot_cycles(const ModuleSlotWear* wear, ModuleSlotIndex slot) {
    uint32_t cycles = 0;
    for(size_t id = ModuleSlotIdNone + 1; id < ModuleSlotIdCount; id++) {
        if(module_slot_libraries[id].slot == slot) cycles += wear->loads[id - 1];
    }
    return cycles;
}

static bool module_slot_header_fits(const ModuleSlotHeader* hdr, ModuleSlotId slot_id) {
    const ModuleSlotIndex slot = module_slot_libraries[slot_id].slot;
    return module_slot_header_is_valid(
               hdr, slot_id, module_slot.fw_build_id, module_slot_areas[slot].size) &&
           hdr->load_address == (uint32_t)module_slot_areas[slot].address &&
           hdr->ram_address == (uint32_t)(size_t)module_slot_ram[slot];
}

static bool module_slot_flash_matches(ModuleSlotId slot_id) {
    const size_t slot_base = module_slot_areas[module_slot_libraries[slot_id].slot].address;
    if(!furi_hal_flash_probe(slot_base, sizeof(ModuleSlotHeader))) return false;

    const ModuleSlotHeader* hdr = (const ModuleSlotHeader*)slot_base;
    if(!module_slot_header_fits(hdr, slot_id)) return false;
    if(!furi_hal_flash_probe(slot_base, hdr->image_size)) return false;

    return crc32_calc_buffer(
               0,
               (const uint8_t*)slot_base + MODULE_SLOT_CRC_START,
               hdr->image_size - MODULE_SLOT_CRC_START) == hdr->payload_crc32;
}

static bool module_slot_verify_file(File* file, const ModuleSlotHeader* hdr, uint8_t* chunk) {
    if(!storage_file_seek(file, MODULE_SLOT_CRC_START, true)) return false;

    uint32_t remaining = hdr->image_size - MODULE_SLOT_CRC_START;
    uint32_t crc = 0;
    while(remaining > 0U) {
        size_t size = MIN(remaining, MODULE_SLOT_CHUNK);
        if(storage_file_read(file, chunk, size) != size) return false;
        crc = crc32_calc_buffer(crc, chunk, size);
        remaining -= size;
    }
    return crc == hdr->payload_crc32;
}

/* Program one page from the file, except its first `skip` bytes.
 *
 * Do NOT use furi_hal_flash_program_page() here. It programs in the flash controller's
 * fast (row) mode, which is only safe from code running in SRAM with every interrupt
 * masked (ST's HAL puts FLASH_Program_Fast() in RAM and calls __disable_irq()). The
 * updater meets that because it is a RAM build (FURI_RAM_EXEC). This loader runs from
 * internal flash while BLE and the rest of the system keep running, so instruction
 * fetches and higher-priority interrupts hit the flash in the middle of a fast-program
 * row. QEMU does not model that; real STM32WB55 silicon faults.
 *
 * furi_hal_flash_write_dword() takes the CPU2 flash semaphore per double word and is the
 * path upstream has long used from flash-resident code with BLE on. Double words that are
 * all 0xFF are skipped: the page was just erased. */
static bool module_slot_program_page(
    File* file,
    size_t slot_base,
    size_t offset,
    size_t image_size,
    size_t skip,
    uint8_t* chunk) {
    const size_t end = MIN(offset + furi_hal_flash_get_page_size(), image_size);

    if(!storage_file_seek(file, offset, true)) return false;
    while(offset < end) {
        size_t size = MIN(end - offset, MODULE_SLOT_CHUNK);
        memset(chunk, 0xFF, MODULE_SLOT_CHUNK);
        if(storage_file_read(file, chunk, size) != size) return false;

        for(size_t i = skip; i < size; i += sizeof(uint64_t)) {
            uint64_t dword;
            memcpy(&dword, chunk + i, sizeof(dword));
            if(dword == UINT64_MAX) continue;
            furi_hal_flash_write_dword(slot_base + offset + i, dword);
        }
        skip = 0;
        offset += size;
    }
    return true;
}

/* A worn page may keep some bits after an erase. Programming those raises a flash error,
 * which the HAL treats as fatal, so look first. */
static bool module_slot_erase_page(size_t address) {
    const size_t page_size = furi_hal_flash_get_page_size();
    for(size_t attempt = 0; attempt < 2; attempt++) {
        furi_hal_flash_erase((uint8_t)furi_hal_flash_get_page_number(address));
        if(!furi_hal_flash_probe(address, page_size)) continue;

        const uint32_t* words = (const uint32_t*)address;
        size_t i = 0;
        while(i < page_size / sizeof(uint32_t) && words[i] == UINT32_MAX)
            i++;
        if(i == page_size / sizeof(uint32_t)) return true;
    }
    return false;
}

/* The order makes a power loss at any point leave an empty slot: page 0 is erased first,
 * and its first double word, without which the header is not valid, is written last. */
static ModuleSlotError module_slot_program(
    File* file,
    const ModuleSlotHeader* hdr,
    size_t slot_base,
    uint64_t wear_dword,
    uint8_t* chunk) {
    const size_t page_size = furi_hal_flash_get_page_size();

    if(!module_slot_erase_page(slot_base)) return ModuleSlotErrorFlash;
    for(size_t offset = page_size; offset < hdr->image_size; offset += page_size) {
        if(!module_slot_erase_page(slot_base + offset)) return ModuleSlotErrorFlash;
        if(!module_slot_program_page(file, slot_base, offset, hdr->image_size, 0, chunk)) {
            return ModuleSlotErrorBadFile;
        }
    }

    if(!module_slot_program_page(file, slot_base, 0, hdr->image_size, sizeof(uint64_t), chunk)) {
        return ModuleSlotErrorBadFile;
    }
    furi_hal_flash_write_dword(slot_base + offsetof(ModuleSlotHeader, wear), wear_dword);

    uint64_t commit;
    memcpy(&commit, hdr, sizeof(commit));
    furi_hal_flash_write_dword(slot_base, commit);
    furi_hal_flash_flush_cache();
    return ModuleSlotErrorNone;
}

static Gui* module_slot_show_banner(const char* label) {
    if(!furi_record_exists(RECORD_GUI)) return NULL;

    Gui* gui = furi_record_open(RECORD_GUI);
    Canvas* canvas = gui_direct_draw_acquire(gui);
    char line[40];
    snprintf(line, sizeof(line), "Loading %s library...", label);

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 64, 32, AlignCenter, AlignCenter, line);
    canvas_commit(canvas);
    return gui;
}

static void module_slot_hide_banner(Gui* gui) {
    if(!gui) return;
    gui_direct_draw_release(gui);
    furi_record_close(RECORD_GUI);
}

static ModuleSlotError
    module_slot_load(Storage* storage, File* file, ModuleSlotId slot_id, uint8_t* chunk) {
    const ModuleSlotLibrary* library = &module_slot_libraries[slot_id];
    const size_t slot_base = module_slot_areas[library->slot].address;
    const uint32_t start_tick = furi_get_tick();
    const bool resident = module_slot_flash_matches(slot_id);

    ModuleSlotHeader hdr;
    ModuleSlotError error = ModuleSlotErrorNone;
    if(!storage_file_open(file, library->filename, FSAM_READ, FSOM_OPEN_EXISTING)) {
        error = ModuleSlotErrorNoFile;
    } else if(
        storage_file_read(file, &hdr, sizeof(hdr)) != sizeof(hdr) ||
        storage_file_size(file) != hdr.image_size ||
        !module_slot_header_fits(&hdr, slot_id) || !module_slot_wear_is_blank(&hdr.wear)) {
        error = ModuleSlotErrorBadFile;
    }

    if(resident) {
        /* The copy in flash works without the file. When the file is there and differs, the
         * library was rebuilt for a firmware that is otherwise the same: take the new one. */
        const ModuleSlotHeader* flash_hdr = (const ModuleSlotHeader*)slot_base;
        if(error != ModuleSlotErrorNone || hdr.payload_crc32 == flash_hdr->payload_crc32) {
            return ModuleSlotErrorNone;
        }
    }

    if(error != ModuleSlotErrorNone) return error;
    ModuleSlotWear wear;
    const size_t next_record = module_slot_journal_read(&wear);
    const uint32_t cycles = module_slot_cycles(&wear, library->slot);
    if(cycles >= furi_hal_flash_get_cycles_count() &&
       !storage_file_exists(storage, MODULE_SLOT_IGNORE_WEAR_PATH)) {
        return resident ? ModuleSlotErrorNone : ModuleSlotErrorWorn;
    }

    /* Nothing in flash has been touched so far. Read the whole file once before that. */
    if(!module_slot_verify_file(file, &hdr, chunk)) {
        return resident ? ModuleSlotErrorNone : ModuleSlotErrorBadFile;
    }

    Gui* gui = module_slot_show_banner(library->label);
    /* Every write waits for the radio core to let go of the flash. While Bluetooth advertises,
     * that makes a load of 5 s take up to a minute. A connection is left alone. */
    const GapState bt_state = gap_get_state();
    const bool bt_paused = bt_state > GapStateIdle && bt_state < GapStateConnected;
    if(bt_paused) furi_hal_bt_stop_advertising();
    module_slot.slots[library->slot].verified = ModuleSlotIdNone;
    if(wear.loads[slot_id - 1] < UINT16_MAX) wear.loads[slot_id - 1]++;
    const uint64_t wear_dword = module_slot_journal_append(next_record, &wear);
    error = module_slot_program(file, &hdr, slot_base, wear_dword, chunk);
    if(error == ModuleSlotErrorNone && !module_slot_flash_matches(slot_id)) {
        error = ModuleSlotErrorFlash;
    }
    if(bt_paused) furi_hal_bt_start_advertising();
    module_slot_hide_banner(gui);

    if(error == ModuleSlotErrorNone) {
        FURI_LOG_I(
            TAG,
            "Loaded %s (%lu B) in %lums, load %lu of %zu",
            library->label,
            hdr.image_size,
            furi_get_tick() - start_tick,
            cycles + 1U,
            furi_hal_flash_get_cycles_count());
    }
    return error;
}

static bool module_slot_ensure_loaded(ModuleSlotId slot_id) {
    const ModuleSlotIndex slot = module_slot_libraries[slot_id].slot;
    if(module_slot.slots[slot].verified == slot_id) return true;
    if(module_slot.failed == slot_id) return false;

    ModuleSlotError error = ModuleSlotErrorFlash;
    if(module_slot.slots[slot].users) {
        error = ModuleSlotErrorInUse;
    } else if(
        furi_hal_flash_module_slots_are_writable() &&
        memmgr_heap_get_max_free_block() > MODULE_SLOT_CHUNK * 2U) {
        Storage* storage = furi_record_open(RECORD_STORAGE);
        File* file = storage_file_alloc(storage);
        uint8_t* chunk = malloc(MODULE_SLOT_CHUNK);
        error = module_slot_load(storage, file, slot_id, chunk);
        free(chunk);
        storage_file_free(file);
        furi_record_close(RECORD_STORAGE);
    }

    if(error == ModuleSlotErrorNone) {
        module_slot.slots[slot].verified = slot_id;
        return true;
    }
    FURI_LOG_E(TAG, "%s: error %d", module_slot_libraries[slot_id].label, error);
    module_slot.failed = slot_id;
    module_slot.error = error;
    return false;
}

bool module_slot_resolve(
    ModuleSlotId slot_id,
    uint32_t hash,
    Elf32_Addr* address,
    const void* api_table_begin,
    const void* api_table_end) {
    if(!address || slot_id <= ModuleSlotIdNone || slot_id >= ModuleSlotIdCount) return false;

    module_slot_lock();
    if(!module_slot.fw_build_id) {
        module_slot.fw_build_id = crc32_calc_buffer(
            0,
            api_table_begin,
            (const uint8_t*)api_table_end - (const uint8_t*)api_table_begin);
    }
    bool ok = module_slot_ensure_loaded(slot_id);
    if(ok) {
        const size_t slot_base = module_slot_areas[module_slot_libraries[slot_id].slot].address;
        const ModuleSlotHeader* hdr = (const ModuleSlotHeader*)slot_base;
        ok = module_slot_find_symbol(
            (const struct sym_entry*)(slot_base + sizeof(ModuleSlotHeader)),
            hdr->symbol_count,
            hash,
            address);
    }
    module_slot_unlock();
    return ok;
}

/************************************** Users **************************************/

uint8_t module_slot_of_address(Elf32_Addr address) {
    for(size_t i = 0; i < ModuleSlotCount; i++) {
        if(address - (uint32_t)module_slot_areas[i].address < module_slot_areas[i].size) {
            return 1U << i;
        }
    }
    return 0;
}

void module_slot_acquire(uint8_t slot_bits) {
    module_slot_lock();
    for(size_t i = 0; i < ModuleSlotCount; i++) {
        if(!(slot_bits & (1U << i))) continue;
        if(module_slot.slots[i].users++ == 0 &&
           module_slot.slots[i].verified != ModuleSlotIdNone) {
            const size_t slot_base = module_slot_areas[i].address;
            const ModuleSlotHeader* hdr = (const ModuleSlotHeader*)slot_base;
            memset(module_slot_ram[i], 0, sizeof(module_slot_ram[i]));
            memcpy(
                module_slot_ram[i], (const void*)(slot_base + hdr->data_offset), hdr->data_size);
        }
    }
    module_slot_unlock();
}

void module_slot_release(uint8_t slot_bits) {
    if(!slot_bits) return;
    module_slot_lock();
    for(size_t i = 0; i < ModuleSlotCount; i++) {
        if(!(slot_bits & (1U << i))) continue;
        furi_check(module_slot.slots[i].users > 0);
        module_slot.slots[i].users--;
    }
    module_slot_unlock();
}

void module_slot_clear_error(void) {
    module_slot_lock();
    module_slot.failed = ModuleSlotIdNone;
    module_slot.error = ModuleSlotErrorNone;
    module_slot_unlock();
}

bool module_slot_get_error(const char** title, const char** text) {
    switch(module_slot.error) {
    case ModuleSlotErrorNoFile:
        *title = "Library Not Found";
        *text = "Check the SD card or\nreinstall the firmware";
        break;
    case ModuleSlotErrorBadFile:
        *title = "Library Damaged";
        *text = "Reinstall the firmware\nto repair the SD card files";
        break;
    case ModuleSlotErrorInUse:
        *title = "Library In Use";
        *text = "NFC and Sub-GHz can't\nrun at the same time";
        break;
    case ModuleSlotErrorWorn:
        *title = "Flash Wear Limit";
        *text = "See ModuleSlots.md for\nwhat to do next";
        break;
    case ModuleSlotErrorFlash:
        *title = "Flash Error";
        *text = "The library could not\nbe stored. Try again";
        break;
    default:
        return false;
    }
    return true;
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

uint8_t module_slot_of_address(Elf32_Addr address) {
    (void)address;
    return 0;
}

void module_slot_acquire(uint8_t slot_bits) {
    (void)slot_bits;
}

void module_slot_release(uint8_t slot_bits) {
    (void)slot_bits;
}

void module_slot_clear_error(void) {
}

bool module_slot_get_error(const char** title, const char** text) {
    (void)title;
    (void)text;
    return false;
}

#endif

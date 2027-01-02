/* Runs the module slot loader against a model of the STM32WB55 flash controller.
 *
 * QEMU accepts flash accesses that the real part refuses or faults on, so the rules that
 * the loader has to keep are checked here instead:
 *   - only erased double words are programmed, one at a time, in the slot or its journal
 *   - fast (row) programming is never used: this code runs from flash
 *   - a double word that lost power halfway has an ECC error, and is not read without
 *     furi_hal_flash_probe(). Those are poisoned, so AddressSanitizer stops the test.
 * Power is cut at every single flash operation, and the device "rebooted" after it. */
#include <furi_hal_flash_i.h>
#include <stdint.h>

#define PAGE        4096U
#define MAIN_PAGES  (FURI_HAL_FLASH_MODULE_SLOT_MAIN_SIZE / PAGE)
#define SMALL_PAGES (FURI_HAL_FLASH_MODULE_SLOT_SMALL_SIZE / PAGE)
#define PAGES       (MAIN_PAGES + SMALL_PAGES + 1U)
#define DWORDS      (PAGE / 8U)

/* Main slot, small slot, journal: the layout of the device at another address */
static union {
    uint8_t bytes[PAGES * PAGE];
    uint64_t dwords[PAGES * DWORDS];
} flash __attribute__((aligned(4096)));

#define SMALL_SLOT (MAIN_PAGES * PAGE)
#define JOURNAL    ((MAIN_PAGES + SMALL_PAGES) * PAGE)
#define MODULE_SLOT_AREAS                                                            \
    {                                                                                \
        {(size_t)flash.bytes, FURI_HAL_FLASH_MODULE_SLOT_MAIN_SIZE}, {               \
            (size_t) flash.bytes + SMALL_SLOT, FURI_HAL_FLASH_MODULE_SLOT_SMALL_SIZE \
        }                                                                            \
    }

#include "../../../lib/flipper_application/module_slots/module_slot.c"

#include <sanitizer/asan_interface.h>
#include <setjmp.h>

const char* __asan_default_options(void);
const char* __asan_default_options(void) {
    return "detect_leaks=0"; /* A power cut leaves its allocations behind */
}

/********************************** Flash model **********************************/

static bool torn[PAGES * DWORDS];

static uint32_t flash_ops;
static uint32_t cut_at; /* Power is lost during this operation, 0 is never */
static jmp_buf power_cut;
static int stuck_page = -1;
static bool radio_stack_overlaps;
static bool gui_shown;

static void set_dword(size_t index, uint64_t value, bool is_torn) {
    __asan_unpoison_memory_region(&flash.dwords[index], 8);
    flash.dwords[index] = value;
    torn[index] = is_torn;
    if(is_torn) __asan_poison_memory_region(&flash.dwords[index], 8);
}

static bool lose_power(void) {
    flash_ops++;
    return cut_at && flash_ops == cut_at;
}

size_t furi_hal_flash_get_module_slot_journal(void) {
    return (size_t)&flash.bytes[JOURNAL];
}
bool furi_hal_flash_module_slots_are_writable(void) {
    return !radio_stack_overlaps;
}
size_t furi_hal_flash_get_page_size(void) {
    return PAGE;
}
size_t furi_hal_flash_get_cycles_count(void) {
    return 10000;
}
int16_t furi_hal_flash_get_page_number(size_t address) {
    return (int16_t)((address - (size_t)flash.bytes) / PAGE);
}
void furi_hal_flash_flush_cache(void) {
}
bool furi_hal_flash_probe(size_t address, size_t size) {
    size_t first = (address - (size_t)flash.bytes) / 8U;
    size_t last = (address + size - 1U - (size_t)flash.bytes) / 8U;
    assert(last < PAGES * DWORDS);
    for(size_t i = first; i <= last; i++) {
        if(torn[i]) return false;
    }
    return true;
}
void furi_hal_flash_erase(uint8_t page) {
    assert(page < PAGES);
    bool cut = lose_power();
    for(size_t i = page * DWORDS; i < (page + 1U) * DWORDS; i++) {
        /* An erase that stops early leaves old, blank and unreadable double words */
        int what = cut ? rand() % 3 : 0;
        if(what == 0) set_dword(i, UINT64_MAX, false);
        if(what == 1) set_dword(i, 0, true);
    }
    if(page == stuck_page) set_dword(page * DWORDS + 77U, UINT64_MAX & ~0x10ULL, false);
    if(cut) longjmp(power_cut, 1);
}
void furi_hal_flash_write_dword(size_t address, uint64_t data) {
    assert(address % 8U == 0);
    size_t i = (address - (size_t)flash.bytes) / 8U;
    assert(i < PAGES * DWORDS);
    assert(!torn[i] && flash.dwords[i] == UINT64_MAX);
    if(lose_power()) {
        int what = rand() % 3;
        if(what == 0) set_dword(i, 0, true);
        if(what == 1) set_dword(i, data, false);
        longjmp(power_cut, 1);
    }
    set_dword(i, data, false);
}
void furi_hal_flash_program_page(uint8_t page, const uint8_t* data, uint16_t length) {
    (void)page;
    (void)data;
    (void)length;
    assert(!"fast programming from flash");
}

/*********************************** Firmware ***********************************/

typedef struct {
    const char* path;
    uint8_t* data;
    size_t size;
} CardFile;
static CardFile card[8];
static uint32_t card_opens;

struct File {
    const CardFile* open;
    size_t pos;
};

static CardFile* card_find(const char* path) {
    for(size_t i = 0; i < 8; i++) {
        if(card[i].path && strcmp(card[i].path, path) == 0) return &card[i];
    }
    return NULL;
}
static void card_remove(const char* path) {
    CardFile* file = card_find(path);
    if(!file) return;
    free(file->data);
    memset(file, 0, sizeof(*file));
}
static void card_put(const char* path, const void* data, size_t size) {
    card_remove(path);
    for(size_t i = 0; i < 8; i++) {
        if(card[i].path) continue;
        card[i] = (CardFile){path, malloc(size + 1U), size};
        memcpy(card[i].data, data, size);
        return;
    }
    assert(!"card is full");
}

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    (void)type;
    return calloc(1, 4);
}
void furi_mutex_free(FuriMutex* mutex) {
    free(mutex);
}
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    (void)timeout;
    assert(*(uint32_t*)mutex == 0); /* Would be a deadlock */
    *(uint32_t*)mutex = 1;
    return FuriStatusOk;
}
FuriStatus furi_mutex_release(FuriMutex* mutex) {
    assert(*(uint32_t*)mutex == 1);
    *(uint32_t*)mutex = 0;
    return FuriStatusOk;
}
int32_t furi_kernel_lock(void) {
    return 0;
}
int32_t furi_kernel_unlock(void) {
    return 0;
}
uint32_t furi_get_tick(void) {
    return 0;
}
bool furi_record_exists(const char* name) {
    (void)name;
    return true;
}
void* furi_record_open(const char* name) {
    return (void*)name;
}
void furi_record_close(const char* name) {
    (void)name;
}
static GapState bt_state = GapStateIdle;
static uint32_t bt_pauses;
GapState gap_get_state(void) {
    return bt_state;
}
void furi_hal_bt_stop_advertising(void) {
    assert(bt_state > GapStateIdle && bt_state < GapStateConnected);
    bt_state = GapStateIdle;
    bt_pauses++;
}
void furi_hal_bt_start_advertising(void) {
    assert(bt_state == GapStateIdle);
    bt_state = GapStateAdvFast;
}
size_t memmgr_heap_get_max_free_block(void) {
    return 100000;
}
Canvas* gui_direct_draw_acquire(Gui* gui) {
    assert(!gui_shown);
    gui_shown = true;
    return (Canvas*)gui;
}
void gui_direct_draw_release(Gui* gui) {
    (void)gui;
    assert(gui_shown);
    gui_shown = false;
}
void canvas_set_font(Canvas* canvas, int font) {
    (void)canvas;
    (void)font;
}
void canvas_draw_str_aligned(Canvas* canvas, int x, int y, int h, int v, const char* str) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)h;
    (void)v;
    (void)str;
}
void canvas_commit(Canvas* canvas) {
    (void)canvas;
}
File* storage_file_alloc(Storage* storage) {
    (void)storage;
    return calloc(1, sizeof(File));
}
void storage_file_free(File* file) {
    free(file);
}
bool storage_file_open(File* file, const char* path, int access, int mode) {
    (void)access;
    (void)mode;
    card_opens++;
    file->open = card_find(path);
    file->pos = 0;
    return file->open != NULL;
}
bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    assert(from_start);
    if(offset > file->open->size) return false;
    file->pos = offset;
    return true;
}
size_t storage_file_read(File* file, void* buffer, size_t size) {
    size = MIN(size, file->open->size - file->pos);
    memcpy(buffer, file->open->data + file->pos, size);
    file->pos += size;
    return size;
}
uint64_t storage_file_size(File* file) {
    return file->open->size;
}
bool storage_file_exists(Storage* storage, const char* path) {
    (void)storage;
    return card_find(path) != NULL;
}
/************************************* Tests *************************************/

static const uint8_t api_table[64] = {1, 2, 3, 4};

#define RFID_SIZE   9001U
#define SUBGHZ_SIZE 10005U
#define NFC_SIZE    (5U * PAGE + 12U)

static const char* slot_path(ModuleSlotId id) {
    return module_slot_libraries[id].filename;
}

/* `version` changes the contents, as a rebuilt library would */
static uint8_t* make_image(ModuleSlotId id, size_t size, uint8_t version) {
    uint8_t* image = malloc(size);
    for(size_t i = 0; i < size; i++)
        image[i] = (uint8_t)(i * 7U + id * 31U + version);
    memset(image + PAGE + 64U, 0xFF, 256); /* Blank double words are not programmed */

    ModuleSlotHeader hdr = {
        .magic = MODULE_SLOT_MAGIC,
        .abi_version = MODULE_SLOT_ABI_VERSION,
        .slot_id = id,
        .image_size = (uint32_t)size,
        .fw_build_id = crc32_calc_buffer(0, api_table, sizeof(api_table)),
        .symbol_count = 2,
        .load_address = (uint32_t)module_slot_areas[module_slot_libraries[id].slot].address,
        .ram_address = (uint32_t)(size_t)module_slot_ram[module_slot_libraries[id].slot],
        .data_offset = (uint32_t)size - 8U,
        .data_size = 8,
        .bss_size = 16,
    };
    memset(&hdr.wear, 0xFF, sizeof(hdr.wear));
    const struct sym_entry symbols[2] = {{0x10U + id, 0x1000U * id + version}, {0x90U, 5}};
    memcpy(image + sizeof(hdr), symbols, sizeof(symbols));
    memcpy(image, &hdr, sizeof(hdr));
    hdr.payload_crc32 =
        crc32_calc_buffer(0, image + MODULE_SLOT_CRC_START, size - MODULE_SLOT_CRC_START);
    memcpy(image, &hdr, sizeof(hdr));
    return image;
}

static void put_image(ModuleSlotId id, uint8_t version) {
    const size_t sizes[] = {0, RFID_SIZE, NFC_SIZE, SUBGHZ_SIZE};
    const size_t size = sizes[id];
    uint8_t* image = make_image(id, size, version);
    card_put(slot_path(id), image, size);
    free(image);
}

static void reboot(void) {
    memset(&module_slot, 0, sizeof(module_slot));
    memset(module_slot_ram, 0xAA, sizeof(module_slot_ram));
    gui_shown = false;
    flash_ops = 0;
    cut_at = 0;
}

static void factory_reset(void) {
    for(size_t i = 0; i < PAGES * DWORDS; i++) {
        /* The slot and journal pages held firmware or an older slot before */
        set_dword(i, ((uint64_t)rand() << 32) ^ (uint64_t)rand(), false);
    }
    stuck_page = -1;
    radio_stack_overlaps = false;
    for(size_t i = 0; i < 8; i++)
        if(card[i].path) card_remove(card[i].path);
    put_image(ModuleSlotIdLfRfid, 1);
    put_image(ModuleSlotIdNfc, 1);
    put_image(ModuleSlotIdSubGhz, 1);
    reboot();
}

static bool resolve(ModuleSlotId id, uint8_t version) {
    Elf32_Addr address = 0;
    if(!module_slot_resolve(id, 0x10U + id, &address, api_table, api_table + sizeof(api_table))) {
        return false;
    }
    assert(address == 0x1000U * id + version);
    const CardFile* file = card_find(slot_path(id));
    if(file) {
        size_t from = offsetof(ModuleSlotHeader, fw_build_id);
        const uint8_t* slot =
            (const uint8_t*)module_slot_areas[module_slot_libraries[id].slot].address;
        assert(memcmp(slot + from, file->data + from, file->size - from) == 0);
    }
    return true;
}

static ModuleSlotError fails(ModuleSlotId id) {
    module_slot_clear_error();
    assert(!resolve(id, 1));
    const char *title, *text;
    assert(module_slot_get_error(&title, &text));
    return module_slot.error;
}

static uint32_t wear_count(void) {
    ModuleSlotWear wear;
    module_slot_journal_read(&wear);
    return module_slot_wear_total(&wear);
}

static void test_swaps(void) {
    factory_reset();
    assert(resolve(ModuleSlotIdNfc, 1));
    assert(wear_count() == 1);

    /* No more writes for the same library, also after a reboot */
    uint32_t ops = flash_ops;
    assert(resolve(ModuleSlotIdNfc, 1) && flash_ops == ops);
    reboot();
    assert(resolve(ModuleSlotIdNfc, 1) && flash_ops == 0);

    assert(resolve(ModuleSlotIdSubGhz, 1));
    assert(resolve(ModuleSlotIdNfc, 1));
    ModuleSlotWear wear;
    module_slot_journal_read(&wear);
    assert(wear.loads[ModuleSlotIdNfc - 1] == 2 && wear.loads[ModuleSlotIdSubGhz - 1] == 1);

    const char *title, *text;
    module_slot_clear_error();
    assert(!module_slot_get_error(&title, &text));
}

/* Advertising stops during a write and comes back, also after a failed one */
static void test_bluetooth(void) {
    factory_reset();
    bt_pauses = 0;
    bt_state = GapStateIdle;
    assert(resolve(ModuleSlotIdNfc, 1) && bt_pauses == 0 && bt_state == GapStateIdle);

    bt_state = GapStateAdvLowPower;
    assert(resolve(ModuleSlotIdSubGhz, 1) && bt_pauses == 1 && bt_state == GapStateAdvFast);
    assert(resolve(ModuleSlotIdSubGhz, 1) && bt_pauses == 1);

    stuck_page = 1;
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorFlash);
    assert(bt_pauses == 2 && bt_state == GapStateAdvFast);
    stuck_page = -1;

    /* A phone stays connected */
    bt_state = GapStateConnected;
    module_slot_clear_error();
    assert(resolve(ModuleSlotIdNfc, 1) && bt_pauses == 2 && bt_state == GapStateConnected);
    bt_state = GapStateIdle;
}

static void test_users(void) {
    factory_reset();
    assert(resolve(ModuleSlotIdNfc, 1));
    const uint8_t* data = card_find(slot_path(ModuleSlotIdNfc))->data + NFC_SIZE - 8U;

    module_slot_acquire(1U << ModuleSlotMain);
    assert(memcmp(module_slot_ram[0], data, 8) == 0);
    for(size_t i = 2; i < 6; i++)
        assert(module_slot_ram[0][i] == 0);

    /* A second user shares the state of the first and does not reset it */
    module_slot_ram[0][0] = 42;
    module_slot_acquire(1U << ModuleSlotMain);
    assert(module_slot_ram[0][0] == 42);

    uint32_t ops = flash_ops;
    assert(fails(ModuleSlotIdSubGhz) == ModuleSlotErrorInUse);
    module_slot_release(1U << ModuleSlotMain);
    assert(fails(ModuleSlotIdSubGhz) == ModuleSlotErrorInUse);
    assert(flash_ops == ops && resolve(ModuleSlotIdNfc, 1));

    module_slot_release(1U << ModuleSlotMain);
    module_slot_clear_error();
    assert(resolve(ModuleSlotIdSubGhz, 1));
}

/* RFID has a slot of its own: apps that need it next to NFC work */
static void test_two_slots(void) {
    factory_reset();
    assert(resolve(ModuleSlotIdNfc, 1));
    module_slot_acquire(1U << ModuleSlotMain);
    assert(resolve(ModuleSlotIdLfRfid, 1));
    module_slot_acquire(1U << ModuleSlotSmall);
    module_slot_ram[ModuleSlotSmall][0] = 7;

    uint32_t ops = flash_ops;
    module_slot_release(1U << ModuleSlotMain);
    assert(resolve(ModuleSlotIdSubGhz, 1) && flash_ops > ops);
    assert(resolve(ModuleSlotIdLfRfid, 1));
    module_slot_acquire(1U << ModuleSlotMain);
    assert(module_slot_ram[ModuleSlotSmall][0] == 7);
    module_slot_release((1U << ModuleSlotMain) | (1U << ModuleSlotSmall));

    const uint32_t main = (uint32_t)module_slot_areas[ModuleSlotMain].address;
    assert(module_slot_of_address(main - 1U) == 0);
    assert(module_slot_of_address(main) == 1);
    assert(module_slot_of_address(main + SMALL_SLOT - 1U) == 1);
    assert(module_slot_of_address(main + SMALL_SLOT) == 2);
    assert(module_slot_of_address(main + JOURNAL) == 0);
}

/* An image that was linked for another place would run into nowhere */
static void test_wrong_address(void) {
    factory_reset();
    uint8_t* image = make_image(ModuleSlotIdLfRfid, RFID_SIZE, 1);
    ModuleSlotHeader* hdr = (ModuleSlotHeader*)image;
    hdr->load_address -= PAGE;
    hdr->payload_crc32 =
        crc32_calc_buffer(0, image + MODULE_SLOT_CRC_START, RFID_SIZE - MODULE_SLOT_CRC_START);
    card_put(slot_path(ModuleSlotIdLfRfid), image, RFID_SIZE);
    free(image);
    assert(fails(ModuleSlotIdLfRfid) == ModuleSlotErrorBadFile && flash_ops == 0);
}

static void test_bad_files(void) {
    factory_reset();
    const char* path = slot_path(ModuleSlotIdNfc);
    assert(resolve(ModuleSlotIdSubGhz, 1));
    uint32_t ops = flash_ops;

    card_remove(path);
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorNoFile);
    /* An app asks for hundreds of symbols: the card is only read for the first */
    uint32_t opens = card_opens;
    assert(!resolve(ModuleSlotIdNfc, 1) && card_opens == opens);

    uint8_t* image = make_image(ModuleSlotIdNfc, NFC_SIZE, 1);
    card_put(path, image, NFC_SIZE - 100U);
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorBadFile);
    card_put(path, image, 20);
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorBadFile);
    card_put(path, image, 0);
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorBadFile);

    for(size_t at = 0; at < NFC_SIZE; at += (at < 64U ? 1U : 997U)) {
        image[at] ^= 0x20;
        card_put(path, image, NFC_SIZE);
        assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorBadFile);
        image[at] ^= 0x20;
    }

    /* The library that was there keeps working, nothing was erased for the bad ones */
    assert(flash_ops == ops && resolve(ModuleSlotIdSubGhz, 1));

    card_put(path, image, NFC_SIZE);
    free(image);
    module_slot_clear_error();
    assert(resolve(ModuleSlotIdNfc, 1));
}

static void test_rebuilt_library(void) {
    factory_reset();
    assert(resolve(ModuleSlotIdNfc, 1));

    /* Same firmware build ID, new library */
    put_image(ModuleSlotIdNfc, 2);
    reboot();
    assert(resolve(ModuleSlotIdNfc, 2) && flash_ops > 0);

    /* No card, or a damaged file: the copy in flash is enough */
    card_find(slot_path(ModuleSlotIdNfc))->size = 10;
    reboot();
    Elf32_Addr address;
    assert(module_slot_resolve(
        ModuleSlotIdNfc, 0x12, &address, api_table, api_table + sizeof(api_table)));
    card_remove(slot_path(ModuleSlotIdNfc));
    reboot();
    assert(resolve(ModuleSlotIdNfc, 2) && flash_ops == 0);

    /* A bit that flipped in flash is found before the code runs */
    flash.bytes[PAGE * 2U + 5U] ^= 1;
    reboot();
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorNoFile);
    put_image(ModuleSlotIdNfc, 2);
    module_slot_clear_error();
    assert(resolve(ModuleSlotIdNfc, 2));
}

/* An erase that stopped early can leave most of a library readable */
static void test_unreadable_flash(void) {
    for(size_t i = 0; i < NFC_SIZE / 8U; i += (i < 16U ? 1U : 101U)) {
        factory_reset();
        assert(resolve(ModuleSlotIdNfc, 1));
        set_dword(i, 0, true);
        reboot();
        assert(resolve(ModuleSlotIdNfc, 1) && flash_ops > 0);
        assert(wear_count() == 2);
    }
}

/* Cut the power at every flash operation of a swap, reboot, and use both libraries */
static void test_power_loss(uint32_t loads_before) {
    volatile uint32_t cuts = 0;
    for(volatile uint32_t at = 1;; at++) {
        factory_reset();
        srand(at + loads_before);
        ModuleSlotWear wear = {0};
        size_t next = 0;
        for(uint32_t i = 0; i < loads_before; i++) {
            /* Fill the journal without programming the slot each time */
            wear.loads[ModuleSlotIdNfc - 1]++;
            module_slot_journal_append(next, &wear);
            next = next ? next + 8U : furi_hal_flash_get_module_slot_journal() + 16U;
        }
        assert(resolve(ModuleSlotIdNfc, 1));
        const uint32_t count = wear_count();
        assert(count == loads_before + 1U);

        reboot();
        cut_at = at;
        bool cut = setjmp(power_cut) != 0;
        if(!cut) {
            assert(resolve(ModuleSlotIdSubGhz, 1));
        } else {
            cuts++;
            reboot();
            assert(resolve(ModuleSlotIdSubGhz, 1));
            /* A load that did not finish may count, but no load may be forgotten */
            assert(wear_count() >= count + 1U && wear_count() <= count + 2U);
        }
        cut_at = 0;
        assert(resolve(ModuleSlotIdNfc, 1));
        reboot();
        assert(resolve(ModuleSlotIdNfc, 1) && flash_ops == 0);
        if(!cut) break;
    }
    assert(cuts > SUBGHZ_SIZE / 16U);
    printf("  %u loads before: recovered from %u power cuts\n", loads_before, cuts);
}

static void test_wear_limit(void) {
    factory_reset();
    assert(resolve(ModuleSlotIdNfc, 1));
    ModuleSlotWear wear = {.loads = {9000, 4000, 5999}};
    module_slot_journal_append(0, &wear);
    assert(resolve(ModuleSlotIdSubGhz, 1)); /* Number 10000 in this slot */

    uint32_t ops = flash_ops;
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorWorn);
    assert(flash_ops == ops && resolve(ModuleSlotIdSubGhz, 1));
    put_image(ModuleSlotIdSubGhz, 2); /* An update does not take the last library away */
    module_slot.slots[ModuleSlotMain].verified = ModuleSlotIdNone;
    Elf32_Addr address;
    assert(module_slot_resolve(
        ModuleSlotIdSubGhz, 0x13, &address, api_table, api_table + sizeof(api_table)));
    assert(flash_ops == ops);

    module_slot_clear_error(); /* The other slot has cycles left */
    assert(resolve(ModuleSlotIdLfRfid, 1));

    card_put(MODULE_SLOT_IGNORE_WEAR_PATH, "", 0);
    module_slot_clear_error();
    assert(resolve(ModuleSlotIdNfc, 1));
}

static void test_worn_page(void) {
    for(int page = 0; page < 3; page++) {
        factory_reset();
        stuck_page = page;
        assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorFlash);
        reboot();
        assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorFlash);
        stuck_page = -1;
        module_slot_clear_error();
        assert(resolve(ModuleSlotIdNfc, 1));
    }
}

static void test_bigger_radio_stack(void) {
    factory_reset();
    radio_stack_overlaps = true;
    assert(fails(ModuleSlotIdNfc) == ModuleSlotErrorFlash);
    assert(flash_ops == 0);
}

int main(void) {
    test_swaps();
    test_bluetooth();
    test_users();
    test_two_slots();
    test_wrong_address();
    test_bad_files();
    test_rebuilt_library();
    test_unreadable_flash();
    test_power_loss(0);
    test_power_loss(DWORDS - 2U); /* The next record needs the journal page erased */
    test_wear_limit();
    test_worn_page();
    test_bigger_radio_stack();
    printf("module_slot flash model tests: OK\n");
    return 0;
}

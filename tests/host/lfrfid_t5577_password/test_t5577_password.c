#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <furi.h>
#include <furi_hal_rfid.h>
#include <storage/storage.h>
#include <lib/lfrfid/tools/t5577.h>
#include <toolbox/keys_dict.h>
#include "t5577_password_dict.h"
#include "t5577_clear.h"
#include "t5577_sniffer.h"
#include "t5577_tag_test.h"

/* --------------------------------------------------------------------------
 * Minimal POSIX-backed Storage shim for real lib/toolbox/keys_dict.c
 * -------------------------------------------------------------------------- */
struct Storage {
    int unused;
};

struct File {
    FILE* fp;
    FS_Error err;
};

static Storage g_storage;
static size_t g_mkdir_count = 0;
static size_t g_file_open_count = 0;
static size_t g_file_close_count = 0;

static void reset_storage_counters(void) {
    g_mkdir_count = 0;
    g_file_open_count = 0;
    g_file_close_count = 0;
}

void* furi_record_open(const char* name) {
    (void)name;
    return &g_storage;
}

void furi_record_close(const char* name) {
    (void)name;
}

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

File* storage_file_alloc(Storage* storage) {
    (void)storage;
    return calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    if(!file) return;
    if(file->fp) fclose(file->fp);
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    g_file_open_count++;
    const char* mode = "rb";
    if(open_mode == FSOM_CREATE_ALWAYS) {
        mode = (access_mode & FSAM_WRITE) ? "wb+" : "rb";
    } else if(open_mode == FSOM_OPEN_ALWAYS) {
        if(access_mode & FSAM_WRITE) {
            // Open existing without truncating, or create if missing
            file->fp = fopen(path, "rb+");
            if(!file->fp) file->fp = fopen(path, "wb+");
            file->err = file->fp ? FSE_OK : FSE_NOT_EXIST;
            return file->fp != NULL;
        }
    } else if(open_mode == FSOM_OPEN_EXISTING) {
        mode = (access_mode & FSAM_WRITE) ? "rb+" : "rb";
    }
    file->fp = fopen(path, mode);
    file->err = file->fp ? FSE_OK : FSE_NOT_EXIST;
    return file->fp != NULL;
}

bool storage_file_close(File* file) {
    if(file->fp) {
        g_file_close_count++;
        fclose(file->fp);
        file->fp = NULL;
    }
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->err;
}

bool storage_file_eof(File* file) {
    return !file->fp || feof(file->fp) != 0;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file->fp) return false;
    return fseek(file->fp, (long)offset, from_start ? SEEK_SET : SEEK_CUR) == 0;
}

uint64_t storage_file_tell(File* file) {
    if(!file->fp) return 0;
    long pos = ftell(file->fp);
    return pos < 0 ? 0 : (uint64_t)pos;
}

uint64_t storage_file_size(File* file) {
    if(!file->fp) return 0;
    long cur = ftell(file->fp);
    fseek(file->fp, 0, SEEK_END);
    long end = ftell(file->fp);
    fseek(file->fp, cur, SEEK_SET);
    return end < 0 ? 0 : (uint64_t)end;
}

bool storage_file_truncate(File* file) {
    if(!file->fp) return false;
    fflush(file->fp);
    return ftruncate(fileno(file->fp), ftell(file->fp)) == 0;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file->fp) return 0;
    return fread(buff, 1, bytes_to_read, file->fp);
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    if(!file->fp) return 0;
    return fwrite(buff, 1, bytes_to_write, file->fp);
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    (void)storage;
    (void)fileinfo;
    struct stat st;
    return stat(path, &st) == 0 ? FSE_OK : FSE_NOT_EXIST;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    (void)storage;
    return remove(path) == 0 ? FSE_OK : FSE_NOT_EXIST;
}

bool storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    void* nextfilename,
    uint8_t max_len) {
    (void)storage;
    (void)dirname;
    (void)filename;
    (void)fileextension;
    (void)nextfilename;
    (void)max_len;
    return false;
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    g_mkdir_count++;
    return true;
}

/* --------------------------------------------------------------------------
 * Virtual T5577 Tag Simulator + Write-Order Recorder
 * -------------------------------------------------------------------------- */
typedef struct {
    uint8_t page;
    uint8_t block;
    bool with_pass;
    bool lock_bit;
    uint32_t password;
    uint32_t data;
} RecordedWrite;

#define MAX_RECORDED_WRITES 64

typedef struct {
    uint32_t page0[8];
    uint32_t page1[4];
    uint16_t half_bit_us;
    bool present;
    bool allow_page1_without_pass;

    bool in_frame;
    bool carrier_paused;
    uint32_t gap_us;
    uint32_t bit_high_us;
    uint8_t bits[80];
    size_t bit_count;

    RecordedWrite writes[MAX_RECORDED_WRITES];
    size_t write_count;

    bool last_read_valid;
    uint8_t last_read_page;
    uint8_t last_read_block;
} VirtualT5577;

static VirtualT5577 g_tag;

static void virtual_tag_reset(void) {
    memset(&g_tag, 0, sizeof(g_tag));
    g_tag.half_bit_us = 256; // RF/64
    g_tag.present = true;
}

static uint32_t bits_to_u32(const uint8_t* bits, size_t offset, size_t len) {
    uint32_t val = 0;
    for(size_t i = 0; i < len; i++) {
        val = (val << 1) | (bits[offset + i] & 1U);
    }
    return val;
}

static void virtual_tag_commit_frame(void) {
    if(!g_tag.in_frame || g_tag.bit_count == 0) {
        g_tag.in_frame = false;
        g_tag.bit_count = 0;
        return;
    }

    bool pwd_enabled = (g_tag.page0[0] & LFRFID_T5577_PWD) != 0;
    uint32_t tag_pass = g_tag.page0[7];

    if(g_tag.bit_count == 38 && !pwd_enabled) {
        // Unprotected write: opcode(2) + lock(1) + data(32) + addr(3)
        uint8_t op = (uint8_t)bits_to_u32(g_tag.bits, 0, 2);
        bool lock = bits_to_u32(g_tag.bits, 2, 1) != 0;
        uint32_t data = bits_to_u32(g_tag.bits, 3, 32);
        uint8_t addr = (uint8_t)bits_to_u32(g_tag.bits, 35, 3);
        uint8_t page = (op == 0b11) ? 1 : 0;

        if(g_tag.write_count < MAX_RECORDED_WRITES) {
            g_tag.writes[g_tag.write_count++] = (RecordedWrite){
                .page = page,
                .block = addr,
                .with_pass = false,
                .lock_bit = lock,
                .password = 0,
                .data = data,
            };
        }
        if(g_tag.present) {
            if(page == 0 && addr < 8) g_tag.page0[addr] = data;
            if(page == 1 && addr < 4) g_tag.page1[addr] = data;
        }
    } else if(g_tag.bit_count == 70) {
        // Password-mode write: opcode(2) + pass(32) + lock(1) + data(32) + addr(3)
        uint8_t op = (uint8_t)bits_to_u32(g_tag.bits, 0, 2);
        uint32_t pass = bits_to_u32(g_tag.bits, 2, 32);
        bool lock = bits_to_u32(g_tag.bits, 34, 1) != 0;
        uint32_t data = bits_to_u32(g_tag.bits, 35, 32);
        uint8_t addr = (uint8_t)bits_to_u32(g_tag.bits, 67, 3);
        uint8_t page = (op == 0b11) ? 1 : 0;

        if(g_tag.write_count < MAX_RECORDED_WRITES) {
            g_tag.writes[g_tag.write_count++] = (RecordedWrite){
                .page = page,
                .block = addr,
                .with_pass = true,
                .lock_bit = lock,
                .password = pass,
                .data = data,
            };
        }
        if(g_tag.present && pwd_enabled && pass == tag_pass) {
            if(page == 0 && addr < 8) g_tag.page0[addr] = data;
            if(page == 1 && addr < 4) g_tag.page1[addr] = data;
        }
    } else if(g_tag.bit_count == 6) {
        // Unprotected direct read: opcode(2) + lock(1=0) + addr(3)
        uint8_t op = (uint8_t)bits_to_u32(g_tag.bits, 0, 2);
        uint8_t addr = (uint8_t)bits_to_u32(g_tag.bits, 3, 3);
        uint8_t page = (op == 0b11) ? 1 : 0;
        bool allowed = !pwd_enabled || (page == 1 && g_tag.allow_page1_without_pass);
        if(g_tag.present && allowed) {
            g_tag.last_read_valid = true;
            g_tag.last_read_page = page;
            g_tag.last_read_block = addr;
        }
    } else if(g_tag.bit_count == 38 && pwd_enabled) {
        // Password-mode direct read: opcode(2) + pass(32) + lock(1=0) + addr(3)
        uint8_t op = (uint8_t)bits_to_u32(g_tag.bits, 0, 2);
        uint32_t pass = bits_to_u32(g_tag.bits, 2, 32);
        uint8_t addr = (uint8_t)bits_to_u32(g_tag.bits, 35, 3);
        uint8_t page = (op == 0b11) ? 1 : 0;
        if(g_tag.present && pass == tag_pass) {
            g_tag.last_read_valid = true;
            g_tag.last_read_page = page;
            g_tag.last_read_block = addr;
        }
    }

    g_tag.in_frame = false;
    g_tag.bit_count = 0;
}

void furi_delay_us(uint32_t microseconds) {
    if(g_tag.carrier_paused) {
        g_tag.gap_us += microseconds;
    } else if(g_tag.in_frame) {
        if(microseconds >= 2000) {
            virtual_tag_commit_frame();
        } else {
            g_tag.bit_high_us += microseconds;
        }
    }
}

void furi_delay_ms(uint32_t milliseconds) {
    (void)milliseconds;
}

void furi_hal_rfid_pins_reset(void) {
}

void furi_hal_rfid_pin_pull_release(void) {
}

void furi_hal_rfid_pin_pull_pulldown(void) {
}

void furi_hal_rfid_tim_read_start(float freq, float duty_cycle) {
    (void)freq;
    (void)duty_cycle;
    g_tag.in_frame = false;
    g_tag.carrier_paused = false;
    g_tag.bit_count = 0;
    g_tag.last_read_valid = false;
}

void furi_hal_rfid_tim_read_pause(void) {
    if(g_tag.in_frame && g_tag.bit_high_us > 0) {
        uint8_t bit = (g_tag.bit_high_us > 320) ? 1 : 0;
        if(g_tag.bit_count < sizeof(g_tag.bits)) {
            g_tag.bits[g_tag.bit_count++] = bit;
        }
        g_tag.bit_high_us = 0;
    }
    g_tag.carrier_paused = true;
    g_tag.gap_us = 0;
}

void furi_hal_rfid_tim_read_continue(void) {
    g_tag.carrier_paused = false;
    if(!g_tag.in_frame && g_tag.gap_us >= 200) {
        g_tag.in_frame = true;
        g_tag.bit_count = 0;
        g_tag.bit_high_us = 0;
    }
}

void furi_hal_rfid_tim_read_stop(void) {
    virtual_tag_commit_frame();
}

static void
    emit_manchester_word(FuriHalRfidReadCaptureCallback cb, void* ctx, uint32_t word, uint16_t hb) {
    // Convert Manchester bit stream into alternating high/low pulse durations
    bool half_levels[64 * 3];
    size_t n = 0;
    for(int rep = 0; rep < 3; rep++) {
        for(int b = 31; b >= 0; b--) {
            bool bit = ((word >> b) & 1U) != 0;
            // Flipper comparator polarity: bit 1 = true->false, bit 0 = false->true
            half_levels[n++] = bit;
            half_levels[n++] = !bit;
        }
    }

    size_t i = 0;
    uint32_t last_high = 0;
    bool have_high = false;
    while(i < n) {
        bool lvl = half_levels[i];
        uint32_t dur = 0;
        while(i < n && half_levels[i] == lvl) {
            dur += hb;
            i++;
        }
        if(lvl) {
            last_high = dur;
            have_high = true;
            cb(true, dur, ctx);
        } else {
            if(!have_high) {
                last_high = 10;
                cb(true, last_high, ctx);
            }
            cb(false, last_high + dur, ctx);
            have_high = false;
        }
    }
}

void furi_hal_rfid_tim_read_capture_start(FuriHalRfidReadCaptureCallback callback, void* context) {
    virtual_tag_commit_frame();
    if(!g_tag.last_read_valid) return;
    uint32_t word = (g_tag.last_read_page == 0) ? g_tag.page0[g_tag.last_read_block] :
                                                  g_tag.page1[g_tag.last_read_block];
    emit_manchester_word(callback, context, word, g_tag.half_bit_us);
}

void furi_hal_rfid_tim_read_capture_stop(void) {
}

/* --------------------------------------------------------------------------
 * Tests
 * -------------------------------------------------------------------------- */
static void test_write_with_mask_page0_order(void) {
    virtual_tag_reset();

    // 1. Write data blocks 1, 2, password block 7, and config block 0 (with PWD=1)
    LFRFIDT5577 data = {0};
    data.block[0] = 0x00148040U | LFRFID_T5577_PWD;
    data.block[1] = 0x11223344U;
    data.block[2] = 0x55667788U;
    data.block[7] = 0xDEADBEEFU;
    data.mask = 0b10000111U;

    t5577_write_with_mask(&data, 0, false, 0);

    // Must write blocks 1, 2, 7 BEFORE block 0!
    assert(g_tag.write_count == 4);
    assert(g_tag.writes[0].block == 1 && !g_tag.writes[0].with_pass && !g_tag.writes[0].lock_bit);
    assert(g_tag.writes[1].block == 2 && !g_tag.writes[1].with_pass && !g_tag.writes[1].lock_bit);
    assert(g_tag.writes[2].block == 7 && !g_tag.writes[2].with_pass && !g_tag.writes[2].lock_bit);
    assert(g_tag.writes[3].block == 0 && !g_tag.writes[3].with_pass && !g_tag.writes[3].lock_bit);

    // Verify tag accepted all 4 blocks cleanly without lockout
    assert(g_tag.page0[1] == 0x11223344U);
    assert(g_tag.page0[2] == 0x55667788U);
    assert(g_tag.page0[7] == 0xDEADBEEFU);
    assert(g_tag.page0[0] == (0x00148040U | LFRFID_T5577_PWD));

    // Unauthenticated read must now fail, authenticated read with 0xDEADBEEF must succeed
    uint32_t read_val = 0;
    assert(!t5577_read_block(0, 0, false, 0, &read_val));
    assert(t5577_read_block(0, 0, true, 0xDEADBEEFU, &read_val));
    assert(read_val == (0x00148040U | LFRFID_T5577_PWD));

    // 2. Clear password: clear block 0 (PWD=0) with active password, then zero block 7 unauthenticated
    g_tag.write_count = 0;
    LFRFIDT5577 clear_b0 = {.block[0] = 0x00148040U, .mask = 0x01U};
    LFRFIDT5577 clear_b7 = {.block[7] = 0, .mask = 0x80U};
    t5577_write_with_mask(&clear_b0, 0, true, 0xDEADBEEFU);
    t5577_write_with_mask(&clear_b7, 0, false, 0);

    assert(g_tag.write_count == 2);
    assert(g_tag.writes[0].block == 0 && g_tag.writes[0].with_pass);
    assert(g_tag.writes[1].block == 7 && !g_tag.writes[1].with_pass);
    assert(g_tag.page0[7] == 0);
    assert(g_tag.page0[0] == 0x00148040U);
    assert(t5577_read_block(0, 0, false, 0, &read_val));
    assert(read_val == 0x00148040U);

    printf("  [OK] test_write_with_mask_page0_order\n");
}

static void test_password_dict_user_system_and_fallback(void) {
    char user_path[] = "/tmp/t5577_user_XXXXXX";
    char sys_path[] = "/tmp/t5577_sys_XXXXXX";
    int fd1 = mkstemp(user_path);
    int fd2 = mkstemp(sys_path);
    assert(fd1 >= 0 && fd2 >= 0);
    close(fd1);
    close(fd2);

    FILE* fp = fopen(user_path, "wb");
    fprintf(fp, "# user dict\ncafebabe\n11223344\n");
    fclose(fp);

    fp = fopen(sys_path, "wb");
    fprintf(fp, "# sys dict\nAABBCCDD\nFEEDFACE\n");
    fclose(fp);

    // 1. Custom -> User -> System iteration order
    T5577PasswordIter* iter = t5577_password_iter_alloc(0x12345678U, true, user_path, sys_path);
    assert(iter != NULL);
    assert(t5577_password_iter_total(iter) == 5);

    uint32_t expected[] = {0x12345678U, 0xCAFEBABEU, 0x11223344U, 0xAABBCCDDU, 0xFEEDFACEU};
    for(size_t i = 0; i < 5; i++) {
        uint32_t pass = 0;
        bool is_custom = false;
        assert(t5577_password_iter_next(iter, &pass, &is_custom));
        assert(pass == expected[i]);
        assert(is_custom == (i == 0));
    }
    uint32_t extra = 0;
    assert(!t5577_password_iter_next(iter, &extra, NULL));
    t5577_password_iter_free(iter);

    // 2. Fallback list when SD files are absent
    iter =
        t5577_password_iter_alloc(0x00000000U, false, "/tmp/nonexistent_u", "/tmp/nonexistent_s");
    assert(iter != NULL);
    uint8_t fb_len = 0;
    const uint32_t* fb = t5577_password_dict_get_fallback(&fb_len);
    assert(fb_len == 127);
    assert(t5577_password_iter_total(iter) == fb_len);
    uint32_t first = 0;
    assert(t5577_password_iter_next(iter, &first, NULL));
    assert(first == fb[0]);
    t5577_password_iter_free(iter);

    // 3. Deduplicated add to user dictionary (case-insensitive)
    assert(t5577_password_dict_add_user(0xCAFEBABEU, user_path) == T5577PasswordDictAddDuplicate);
    assert(t5577_password_dict_add_user(0x99887766U, user_path) == T5577PasswordDictAddOK);
    assert(t5577_password_dict_add_user(0x99887766U, user_path) == T5577PasswordDictAddDuplicate);

    // 4. Verify shipped system dictionary asset parses with 127 keys
    const char* asset_path = "applications/main/lfrfid/resources/lfrfid/assets/t5577_dict.lfrfid";
    assert(keys_dict_check_presence(asset_path));
    KeysDict* asset_dict = keys_dict_alloc(asset_path, KeysDictModeOpenExisting, 4);
    assert(asset_dict != NULL);
    assert(keys_dict_get_total_keys(asset_dict) == 127);
    keys_dict_free(asset_dict);

    unlink(user_path);
    unlink(sys_path);
    printf("  [OK] test_password_dict_user_system_and_fallback\n");
}

static void cancel_after_two_cb(uint32_t current, uint32_t total, bool is_custom, void* ctx) {
    (void)total;
    (void)is_custom;
    volatile bool* running = ctx;
    if(current >= 2) {
        *running = false;
    }
}

static void test_clear_t5577_workflows(void) {
    char user_path[] = "/tmp/t5577_clr_u_XXXXXX";
    char sys_path[] = "/tmp/t5577_clr_s_XXXXXX";
    int fd1 = mkstemp(user_path);
    int fd2 = mkstemp(sys_path);
    assert(fd1 >= 0 && fd2 >= 0);
    close(fd1);
    close(fd2);

    FILE* fp = fopen(user_path, "wb");
    fprintf(fp, "CAFEBABE\n");
    fclose(fp);

    fp = fopen(sys_path, "wb");
    fprintf(fp, "11111111\n22222222\n33333333\n");
    fclose(fp);

    // 1. No tag present -> MUST fail
    virtual_tag_reset();
    g_tag.present = false;
    volatile bool running = true;
    T5577ClearInfo info = {0};
    T5577ClearResult res =
        t5577_clear_password_run(&running, 0x00000000U, user_path, sys_path, NULL, NULL, &info);
    assert(res == T5577ClearResultFailed);

    // 2. Tag protected with password in user dict -> unlocks and stops early!
    virtual_tag_reset();
    g_tag.page0[0] = 0x00148040U | LFRFID_T5577_PWD;
    g_tag.page0[7] = 0xCAFEBABEU;
    running = true;
    res = t5577_clear_password_run(&running, 0x01020304U, user_path, sys_path, NULL, NULL, &info);
    assert(res == T5577ClearResultSuccess);
    assert(info.matched_password == 0xCAFEBABEU);
    assert(info.attempts == 2); // custom (wrong) + user dict entry 1 (match) -> stopped early!
    assert((g_tag.page0[0] & LFRFID_T5577_PWD) == 0);
    assert(g_tag.page0[7] == 0);

    // 3. Tag already unprotected -> returns AlreadyClear and leaves the tag untouched, even
    //    when its configuration and block 7 differ from the values a clear would write
    virtual_tag_reset();
    g_tag.page0[0] = 0x00148060U;
    g_tag.page0[7] = 0x12345678U;
    running = true;
    res = t5577_clear_password_run(&running, 0x01020304U, user_path, sys_path, NULL, NULL, &info);
    assert(res == T5577ClearResultAlreadyClear);
    assert(info.attempts == 0);
    assert(g_tag.write_count == 0);
    assert(g_tag.page0[0] == 0x00148060U);
    assert(g_tag.page0[7] == 0x12345678U);

    // 4. Cancellation via running flag
    virtual_tag_reset();
    g_tag.page0[0] = 0x00148040U | LFRFID_T5577_PWD;
    g_tag.page0[7] = 0x99999999U; // not in dicts
    running = true;
    res = t5577_clear_password_run(
        &running, 0x01020304U, user_path, sys_path, cancel_after_two_cb, (void*)&running, &info);
    assert(res == T5577ClearResultCancelled);
    assert(info.attempts <= 2);

    unlink(user_path);
    unlink(sys_path);
    printf("  [OK] test_clear_t5577_workflows\n");
}

static bool feed_downlink_bits(
    T5577SnifferDecoder* dec,
    const uint8_t* bits,
    size_t count,
    uint32_t jitter_us,
    T5577SniffedFrame* out) {
    // Start gap
    assert(!t5577_sniffer_feed_pulse(dec, false, 240, out));
    for(size_t i = 0; i < count; i++) {
        uint32_t high = (bits[i] ? 448U : 192U) + ((i & 1U) ? jitter_us : 0U);
        assert(!t5577_sniffer_feed_pulse(dec, true, high, out));
        assert(!t5577_sniffer_feed_pulse(dec, false, 144, out));
    }
    // Programming pause (carrier ON > 620 us) finalizes the frame
    return t5577_sniffer_feed_pulse(dec, true, 5600, out);
}

static void push_u32_bits(uint8_t* dst, size_t* idx, uint32_t val, size_t nbits) {
    for(size_t i = 0; i < nbits; i++) {
        dst[(*idx)++] = (uint8_t)((val >> (nbits - 1 - i)) & 1U);
    }
}

static void test_sniffer_and_user_dict_dedup(void) {
    T5577SnifferDecoder dec;
    t5577_sniffer_reset(&dec);

    // 1. 70-bit Password-Mode Write (Page 0, Block 2, pass=0xA1B2C3D4, data=0x55AA1234)
    uint8_t bits70[70];
    size_t idx = 0;
    push_u32_bits(bits70, &idx, 0b10U, 2);
    push_u32_bits(bits70, &idx, 0xA1B2C3D4U, 32);
    push_u32_bits(bits70, &idx, 0U, 1);
    push_u32_bits(bits70, &idx, 0x55AA1234U, 32);
    push_u32_bits(bits70, &idx, 2U, 3);
    assert(idx == 70);

    T5577SniffedFrame frame = {0};
    assert(feed_downlink_bits(&dec, bits70, 70, 12, &frame));
    assert(frame.from_pwd_mode);
    assert(frame.page == 0);
    assert(frame.block == 2);
    assert(frame.password == 0xA1B2C3D4U);
    assert(frame.data == 0x55AA1234U);

    // 2. Save sniffed password to SD user dict without duplicates
    char user_path[] = "/tmp/t5577_sniff_XXXXXX";
    int fd = mkstemp(user_path);
    assert(fd >= 0);
    close(fd);
    unlink(user_path);

    assert(t5577_password_dict_add_user(frame.password, user_path) == T5577PasswordDictAddOK);
    assert(
        t5577_password_dict_add_user(frame.password, user_path) == T5577PasswordDictAddDuplicate);

    KeysDict* dict = keys_dict_alloc(user_path, KeysDictModeOpenExisting, 4);
    assert(keys_dict_get_total_keys(dict) == 1);
    keys_dict_free(dict);

    // 3. 38-bit unprotected block 7 write followed by block 0 with PWD=1
    uint8_t bits38_b7[38];
    idx = 0;
    push_u32_bits(bits38_b7, &idx, 0b10U, 2);
    push_u32_bits(bits38_b7, &idx, 0U, 1);
    push_u32_bits(bits38_b7, &idx, 0xBEEF1234U, 32);
    push_u32_bits(bits38_b7, &idx, 7U, 3);
    assert(!feed_downlink_bits(&dec, bits38_b7, 38, 0, &frame));

    uint8_t bits38_b0[38];
    idx = 0;
    push_u32_bits(bits38_b0, &idx, 0b10U, 2);
    push_u32_bits(bits38_b0, &idx, 0U, 1);
    push_u32_bits(bits38_b0, &idx, 0x00148040U | LFRFID_T5577_PWD, 32);
    push_u32_bits(bits38_b0, &idx, 0U, 3);
    assert(feed_downlink_bits(&dec, bits38_b0, 38, 0, &frame));
    assert(!frame.from_pwd_mode);
    assert(frame.password == 0xBEEF1234U);

    // 4. Reject invalid opcode (0b01) on 70-bit frame
    bits70[0] = 0;
    bits70[1] = 1;
    assert(!feed_downlink_bits(&dec, bits70, 70, 0, &frame));

    unlink(user_path);
    printf("  [OK] test_sniffer_and_user_dict_dedup\n");
}

static void test_tag_test_states(void) {
    char user_path[] = "/tmp/t5577_test_u_XXXXXX";
    int fd = mkstemp(user_path);
    assert(fd >= 0);
    close(fd);
    FILE* fp = fopen(user_path, "wb");
    fprintf(fp, "DEAD1234\n");
    fclose(fp);

    volatile bool running = true;
    T5577ProbeInfo info = {0};

    // 1. Unprotected T5577
    virtual_tag_reset();
    g_tag.page0[0] = 0x00148040U;
    t5577_probe_tag(&running, 0, user_path, &info);
    assert(info.result == T5577ProbeResultUnprotected);
    assert(info.has_block0 && info.block0 == 0x00148040U);

    // 2. Password-protected T5577 (matched via user dict)
    virtual_tag_reset();
    g_tag.page0[0] = 0x00148040U | LFRFID_T5577_PWD;
    g_tag.page0[7] = 0xDEAD1234U;
    t5577_probe_tag(&running, 0, user_path, &info);
    assert(info.result == T5577ProbeResultPasswordProtected);
    assert(info.password_known && info.password == 0xDEAD1234U);
    assert(info.has_block0 && info.block0 == (0x00148040U | LFRFID_T5577_PWD));

    // 3. Password-protected T5577 (unknown password, Page 1 responds)
    virtual_tag_reset();
    g_tag.page0[0] = 0x00148040U | LFRFID_T5577_PWD;
    g_tag.page0[7] = 0x77777777U;
    g_tag.page1[0] = 0xE0151234U;
    g_tag.allow_page1_without_pass = true;
    t5577_probe_tag(&running, 0, user_path, &info);
    assert(info.result == T5577ProbeResultPasswordProtected);
    assert(!info.password_known);

    // 4. Absent or non-T5577 tag
    virtual_tag_reset();
    g_tag.present = false;
    t5577_probe_tag(&running, 0, user_path, &info);
    assert(info.result == T5577ProbeResultNotT5577);

    // 5. Cancelled
    running = false;
    t5577_probe_tag(&running, 0, user_path, &info);
    assert(info.result == T5577ProbeResultCancelled);

    unlink(user_path);
    printf("  [OK] test_tag_test_states\n");
}

static void test_password_dict_batch_dedup(void) {
    char user_path[] = "/tmp/t5577_batch_XXXXXX";
    int fd = mkstemp(user_path);
    assert(fd >= 0);
    close(fd);

    // Pre-populate with mixed-case entries
    FILE* fp = fopen(user_path, "wb");
    assert(fp != NULL);
    fprintf(fp, "# existing user dict\ncafebabe\n11223344\n");
    fclose(fp);

    // 1. Empty batch performs zero storage operations
    reset_storage_counters();
    T5577PasswordDictBatchResult batch = {0};
    assert(t5577_password_dict_add_user_batch(NULL, 0, user_path, &batch));
    assert(batch.added == 0 && batch.duplicates == 0 && batch.errors == 0);
    assert(g_mkdir_count == 0 && g_file_open_count == 0 && g_file_close_count == 0);

    // 2. Batch with case-insensitive disk duplicates, intra-batch duplicates, and new passwords
    const uint32_t candidates[] = {
        0xCAFEBABEU, // matches lowercase "cafebabe" on disk
        0xDEADBEEFU, // new
        0x11223344U, // matches uppercase "11223344" on disk
        0xDEADBEEFU, // intra-batch duplicate
        0xA1B2C3D4U, // new
        0xA1B2C3D4U, // intra-batch duplicate
    };
    reset_storage_counters();
    assert(t5577_password_dict_add_user_batch(
        candidates, sizeof(candidates) / sizeof(candidates[0]), user_path, &batch));
    assert(batch.added == 2);
    assert(batch.duplicates == 4);
    assert(batch.errors == 0);
    assert(g_mkdir_count == 0);
    assert(g_file_open_count == 1);
    assert(g_file_close_count == 1);

    // Verify dictionary contains exactly the 4 unique keys
    KeysDict* dict = keys_dict_alloc(user_path, KeysDictModeOpenExisting, 4);
    assert(dict != NULL);
    assert(keys_dict_get_total_keys(dict) == 4);
    uint32_t expected[] = {0xCAFEBABEU, 0x11223344U, 0xDEADBEEFU, 0xA1B2C3D4U};
    for(size_t i = 0; i < 4; i++) {
        uint8_t key[4];
        assert(keys_dict_get_next_key(dict, key, sizeof(key)));
        uint32_t val = ((uint32_t)key[0] << 24) | ((uint32_t)key[1] << 16) |
                       ((uint32_t)key[2] << 8) | (uint32_t)key[3];
        assert(val == expected[i]);
    }
    keys_dict_free(dict);

    // 3. Re-flushing the same batch adds nothing in a single open/close cycle
    reset_storage_counters();
    assert(t5577_password_dict_add_user_batch(
        candidates, sizeof(candidates) / sizeof(candidates[0]), user_path, &batch));
    assert(batch.added == 0);
    assert(batch.duplicates == 6);
    assert(batch.errors == 0);
    assert(g_file_open_count == 1);
    assert(g_file_close_count == 1);

    // 4. Default path (user_path == NULL) runs at most two mkdir calls and one open cycle
    const uint32_t default_batch[] = {0x12345678U, 0x12345678U, 0x87654321U};
    reset_storage_counters();
    bool default_ok = t5577_password_dict_add_user_batch(
        default_batch, sizeof(default_batch) / sizeof(default_batch[0]), NULL, &batch);
    (void)default_ok; // /ext does not exist on host; verify call counts regardless
    assert(g_mkdir_count == 2);
    assert(g_file_open_count == 1);

    // 5. Large batch (> 64 entries) exercises heap fallback without leaks or duplicates
    uint32_t large_batch[70];
    for(size_t i = 0; i < 70; i++) {
        large_batch[i] = 0x50000000U + (uint32_t)i;
    }
    reset_storage_counters();
    assert(t5577_password_dict_add_user_batch(large_batch, 70, user_path, &batch));
    assert(batch.added == 70 && batch.duplicates == 0 && batch.errors == 0);
    assert(g_file_open_count == 1 && g_file_close_count == 1);

    unlink(user_path);
    printf("  [OK] test_password_dict_batch_dedup\n");
}

static void test_sniffer_session_repeated_frames_and_batch_flush(void) {
    T5577SnifferDecoder dec;
    T5577SniffSession session;
    t5577_sniffer_reset(&dec);
    t5577_sniff_session_reset(&session);

    char user_path[] = "/tmp/t5577_sniff_batch_XXXXXX";
    int fd = mkstemp(user_path);
    assert(fd >= 0);
    close(fd);
    unlink(user_path);

    // 1. Simulate an 8-block protected T5577 write with one repeated password:
    //    zero storage operations during active pulse capture.
    reset_storage_counters();
    size_t decoded_frames = 0;
    for(uint8_t blk = 0; blk < LFRFID_T5577_BLOCK_COUNT; blk++) {
        uint8_t bits70[70];
        size_t idx = 0;
        push_u32_bits(bits70, &idx, 0b10U, 2);
        push_u32_bits(bits70, &idx, 0xA1B2C3D4U, 32);
        push_u32_bits(bits70, &idx, 0U, 1);
        push_u32_bits(bits70, &idx, 0x10000000U + blk, 32);
        push_u32_bits(bits70, &idx, blk, 3);
        assert(idx == 70);

        T5577SniffedFrame frame = {0};
        assert(feed_downlink_bits(&dec, bits70, 70, 8, &frame));
        assert(frame.password == 0xA1B2C3D4U);
        assert(frame.block == blk);
        decoded_frames++;

        T5577SniffSessionAddResult res = t5577_sniff_session_add(&session, frame.password);
        if(blk == 0) {
            assert(res == T5577SniffSessionAddQueued);
        } else {
            assert(res == T5577SniffSessionAddDuplicate);
        }
    }
    assert(decoded_frames == LFRFID_T5577_BLOCK_COUNT);
    assert(session.count == 1);
    assert(session.passwords[0] == 0xA1B2C3D4U);
    assert(g_mkdir_count == 0 && g_file_open_count == 0 && g_file_close_count == 0);

    // 2. Capture a second distinct password in the same session (repeated twice)
    assert(t5577_sniff_session_add(&session, 0xBEEF1234U) == T5577SniffSessionAddQueued);
    assert(t5577_sniff_session_add(&session, 0xBEEF1234U) == T5577SniffSessionAddDuplicate);
    assert(session.count == 2);
    assert(g_mkdir_count == 0 && g_file_open_count == 0 && g_file_close_count == 0);

    // 3. Single batch flush on exit opens and closes KeysDict once
    T5577PasswordDictBatchResult batch = {0};
    assert(
        t5577_password_dict_add_user_batch(session.passwords, session.count, user_path, &batch));
    assert(batch.added == 2 && batch.duplicates == 0 && batch.errors == 0);
    assert(g_file_open_count == 1 && g_file_close_count == 1);

    KeysDict* dict = keys_dict_alloc(user_path, KeysDictModeOpenExisting, 4);
    assert(dict != NULL);
    assert(keys_dict_get_total_keys(dict) == 2);
    keys_dict_free(dict);

    // 4. Bounded session buffer handles full state safely without corrupting queued entries
    t5577_sniff_session_reset(&session);
    for(size_t i = 0; i < T5577_SNIFF_SESSION_CAPACITY; i++) {
        assert(
            t5577_sniff_session_add(&session, 0x20000000U + (uint32_t)i) ==
            T5577SniffSessionAddQueued);
    }
    assert(session.count == T5577_SNIFF_SESSION_CAPACITY);
    assert(t5577_sniff_session_add(&session, 0x20000005U) == T5577SniffSessionAddDuplicate);
    assert(t5577_sniff_session_add(&session, 0x99999999U) == T5577SniffSessionAddFull);
    assert(session.count == T5577_SNIFF_SESSION_CAPACITY);
    assert(session.passwords[0] == 0x20000000U);
    assert(
        session.passwords[T5577_SNIFF_SESSION_CAPACITY - 1] ==
        0x20000000U + (uint32_t)(T5577_SNIFF_SESSION_CAPACITY - 1));

    unlink(user_path);
    printf("  [OK] test_sniffer_session_repeated_frames_and_batch_flush\n");
}

int main(void) {
    printf("Running T5577 password suite host tests...\n");
    test_write_with_mask_page0_order();
    test_password_dict_user_system_and_fallback();
    test_password_dict_batch_dedup();
    test_clear_t5577_workflows();
    test_sniffer_and_user_dict_dedup();
    test_sniffer_session_repeated_frames_and_batch_flush();
    test_tag_test_states();
    printf("All T5577 password suite host tests passed!\n");
    return 0;
}

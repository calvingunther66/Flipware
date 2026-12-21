#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <furi.h>
#include <furi_hal_rfid.h>
#include <storage/storage.h>
#include <lib/lfrfid/tools/t5577.h>
#include "t5577_dump.h"

/* --------------------------------------------------------------------------
 * Minimal POSIX-backed Storage shim for real lib/flipper_format
 * -------------------------------------------------------------------------- */
struct Storage {
    int unused;
};

struct File {
    FILE* fp;
    FS_Error err;
};

static Storage g_storage;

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
    File* f = calloc(1, sizeof(File));
    return f;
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
    const char* mode = "rb";
    if(open_mode == FSOM_CREATE_ALWAYS || open_mode == FSOM_OPEN_ALWAYS) {
        mode = (access_mode & FSAM_WRITE) ? "wb+" : "rb";
    } else if(open_mode == FSOM_OPEN_EXISTING) {
        mode = (access_mode & FSAM_WRITE) ? "rb+" : "rb";
    }
    file->fp = fopen(path, mode);
    file->err = file->fp ? FSE_OK : FSE_NOT_EXIST;
    return file->fp != NULL;
}

bool storage_file_close(File* file) {
    if(file->fp) {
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
    (void)path;
    (void)fileinfo;
    return FSE_NOT_IMPLEMENTED;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    (void)storage;
    return remove(path) == 0 ? FSE_OK : FSE_NOT_EXIST;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    (void)storage;
    return rename(old_path, new_path) == 0 ? FSE_OK : FSE_NOT_EXIST;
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

/* --------------------------------------------------------------------------
 * Virtual T5577 tag simulator + RFID HAL mock
 * -------------------------------------------------------------------------- */
typedef struct {
    uint32_t page0[8];
    uint32_t page1[4];
    uint16_t half_bit_us;
    bool seq_terminator;
    bool present;
    bool inject_noise;
    int32_t jitter_us;

    // Captured command bits between start gap and stop/capture
    bool in_frame;
    bool carrier_paused;
    uint32_t gap_us;
    uint32_t bit_high_us;
    uint8_t bits[80];
    size_t bit_count;

    // Verification counters
    size_t write_frames;
    size_t lock_bits_set;
    size_t read_frames;
    bool last_read_valid;
    uint8_t last_read_page;
    uint8_t last_read_block;
} VirtualT5577;

static VirtualT5577 g_tag;

static void virtual_tag_reset(uint16_t half_bit_us) {
    memset(&g_tag, 0, sizeof(g_tag));
    g_tag.half_bit_us = half_bit_us;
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

    size_t n = g_tag.bit_count;
    uint8_t opcode = (uint8_t)((g_tag.bits[0] << 1) | g_tag.bits[1]);
    bool tag_pwd_enabled = (g_tag.page0[0] & LFRFID_T5577_PWD) != 0;
    uint32_t tag_pwd = g_tag.page0[7];

    if(opcode == 0b10 || opcode == 0b11) {
        uint8_t page = (opcode == 0b11) ? 1 : 0;
        if(n == 6 || n == 38 || n == 70) {
            bool has_pass = (n == 38 || n == 70);
            bool is_write = false;
            size_t pos = 2;

            // Disambiguate 38-bit frame:
            //   - Unprotected write: 2(op) + 1(lock) + 32(data) + 3(addr) = 38 bits
            //   - Protected read:    2(op) + 32(pass) + 1(lock) + 3(addr) = 38 bits
            // We distinguish by whether a program delay (5600 us) followed, or by tag PWD mode:
            // In our simulator, write frames have >= 5000 us delay after last gap before reset.
            // Here we check g_tag.bit_high_us >= 4000 us for write vs read.
            if(n == 70) {
                is_write = true;
                has_pass = true;
            } else if(n == 6) {
                is_write = false;
                has_pass = false;
            } else {
                // n == 38
                if(g_tag.bit_high_us >= 4000) {
                    is_write = true;
                    has_pass = false;
                } else {
                    is_write = false;
                    has_pass = true;
                }
            }

            uint32_t pass = 0;
            if(has_pass) {
                pass = bits_to_u32(g_tag.bits, pos, 32);
                pos += 32;
            }
            bool lock_bit = g_tag.bits[pos++] != 0;
            uint32_t wdata = 0;
            if(is_write) {
                wdata = bits_to_u32(g_tag.bits, pos, 32);
                pos += 32;
            }
            uint8_t addr = (uint8_t)bits_to_u32(g_tag.bits, pos, 3);

            bool pass_ok = !tag_pwd_enabled || (has_pass && pass == tag_pwd);
            if(is_write) {
                g_tag.write_frames++;
                if(lock_bit) g_tag.lock_bits_set++;
                if(g_tag.present && pass_ok) {
                    if(page == 0 && addr < 8) {
                        g_tag.page0[addr] = wdata;
                    } else if(page == 1 && addr < 4) {
                        g_tag.page1[addr] = wdata;
                    }
                }
            } else {
                g_tag.read_frames++;
                assert(!lock_bit);
                g_tag.last_read_valid = g_tag.present && pass_ok;
                g_tag.last_read_page = page;
                g_tag.last_read_block = addr;
            }
        }
    }

    g_tag.in_frame = false;
    g_tag.bit_count = 0;
    g_tag.bit_high_us = 0;
}

void furi_delay_us(uint32_t microseconds) {
    if(g_tag.carrier_paused) {
        g_tag.gap_us += microseconds;
    } else {
        g_tag.bit_high_us += microseconds;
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
    g_tag.bit_count = 0;
    g_tag.carrier_paused = false;
    g_tag.bit_high_us = 0;
    g_tag.gap_us = 0;
    g_tag.last_read_valid = false;
}

void furi_hal_rfid_tim_read_pause(void) {
    if(g_tag.in_frame && g_tag.bit_high_us > 0) {
        if(g_tag.bit_high_us >= 3000) {
            // Program/wait delay ended previous frame
            virtual_tag_commit_frame();
        } else if(g_tag.bit_count < sizeof(g_tag.bits)) {
            g_tag.bits[g_tag.bit_count++] = (g_tag.bit_high_us > 320) ? 1 : 0;
        }
    }
    g_tag.bit_high_us = 0;
    g_tag.gap_us = 0;
    g_tag.carrier_paused = true;
}

void furi_hal_rfid_tim_read_continue(void) {
    g_tag.carrier_paused = false;
    if(g_tag.gap_us >= 200) {
        // Start gap (30 * 8 = 240 us)
        if(g_tag.in_frame) {
            virtual_tag_commit_frame();
        }
        g_tag.in_frame = true;
        g_tag.bit_count = 0;
    }
    g_tag.gap_us = 0;
    g_tag.bit_high_us = 0;
}

void furi_hal_rfid_tim_read_stop(void) {
    virtual_tag_commit_frame();
}

// Synthesize Manchester edges matching Flipper comparator polarity (!level => High, level => Low)
// In protocol_em4100.c / manchester_decoder.c:
//   bit 1 = transition to Mid1 (High -> Low? Wait: in transitions[],
//   Mid1 -> ShortLow -> Start1 -> ShortHigh -> Mid1 (bit 1),
//   Mid1 -> LongLow -> Mid0 (bit 0),
//   Mid0 -> ShortHigh -> Start0 -> ShortLow -> Mid0 (bit 0),
//   Mid0 -> LongHigh -> Mid1 (bit 1)).
// Therefore:
//   bit 1 has first half = Low (comparator level=true), second half = High (comparator level=false)
//   bit 0 has first half = High (comparator level=false), second half = Low (comparator level=true)
static void emit_manchester_block(
    FuriHalRfidReadCaptureCallback cb,
    void* context,
    uint32_t word,
    uint16_t hb,
    bool with_st,
    int32_t jitter) {
    // Build raw half-bit levels: 3 repetitions of 32 bits (64 half-bits each)
    bool half_levels[3 * 64 + 16];
    size_t nh = 0;

    for(int rep = 0; rep < 3; rep++) {
        if(with_st) {
            // Sequence terminator: 4 half-bits low (comparator level=true)
            for(int k = 0; k < 4; k++) {
                half_levels[nh++] = true;
            }
        }
        for(int b = 31; b >= 0; b--) {
            bool bit = ((word >> b) & 1U) != 0;
            if(bit) {
                half_levels[nh++] = true; // Low (level=true)
                half_levels[nh++] = false; // High (level=false)
            } else {
                half_levels[nh++] = false; // High (level=false)
                half_levels[nh++] = true; // Low (level=true)
            }
        }
    }

    // Run-length encode into alternating (level, duration) pulses and feed TIM2 CC3/CC4 style:
    // CC3: cb(true, high_dur)
    // CC4: cb(false, high_dur + low_dur)
    uint32_t pending_high = 0;
    bool have_high = false;
    size_t i = 0;
    while(i < nh) {
        bool lvl = half_levels[i];
        size_t run = 1;
        while(i + run < nh && half_levels[i + run] == lvl) {
            run++;
        }
        int32_t dur_i = (int32_t)(run * hb) + ((i & 1) ? jitter : -jitter);
        uint32_t dur = (dur_i > 24) ? (uint32_t)dur_i : 24U;
        if(lvl) {
            pending_high = dur;
            have_high = true;
            cb(true, pending_high, context);
        } else {
            if(!have_high) {
                // Lead-in falling edge before first low pulse (ignored as < 24 us by capture cb)
                pending_high = 10;
                cb(true, pending_high, context);
            }
            cb(false, pending_high + dur, context);
            have_high = false;
        }
        i += run;
    }
}

void furi_hal_rfid_tim_read_capture_start(FuriHalRfidReadCaptureCallback callback, void* context) {
    virtual_tag_commit_frame();
    if(!g_tag.last_read_valid) return;

    if(g_tag.inject_noise) {
        for(uint32_t i = 0; i < 60; i++) {
            uint32_t hi = 70 + (i * 37) % 190;
            uint32_t lo = 90 + (i * 53) % 210;
            callback(true, hi, context);
            callback(false, hi + lo, context);
        }
        return;
    }

    uint32_t word = (g_tag.last_read_page == 0) ? g_tag.page0[g_tag.last_read_block] :
                                                  g_tag.page1[g_tag.last_read_block];
    emit_manchester_block(
        callback, context, word, g_tag.half_bit_us, g_tag.seq_terminator, g_tag.jitter_us);
}

void furi_hal_rfid_tim_read_capture_stop(void) {
}

/* --------------------------------------------------------------------------
 * Test cases
 * -------------------------------------------------------------------------- */
static void test_read_unprotected_all_bitrates(void) {
    const uint16_t bitrates[] = {256, 128, 64, 160, 200, 400, 512};
    for(size_t b = 0; b < sizeof(bitrates) / sizeof(bitrates[0]); b++) {
        virtual_tag_reset(bitrates[b]);
        g_tag.jitter_us = (int32_t)(bitrates[b] / 10);
        g_tag.page0[0] = 0x00148040U;
        g_tag.page0[1] = 0xFF812345U;
        g_tag.page0[2] = 0xDEADBEEFU;
        g_tag.page0[3] = 0x00000000U;
        g_tag.page0[4] = 0xFFFFFFFFU;
        g_tag.page0[5] = 0xA55AA55AU;
        g_tag.page0[6] = 0x12345678U;
        g_tag.page0[7] = 0xCAFEBABEU;

        g_tag.page1[0] = 0x00000000U;
        g_tag.page1[1] = 0xE0151234U;
        g_tag.page1[2] = 0x56789ABCU;
        g_tag.page1[3] = 0x00000001U;

        LFRFIDT5577 p0 = {0};
        LFRFIDT5577 p1 = {0};
        assert(t5577_read_page(&p0, 0, false, 0));
        assert(p0.mask == 0xFFU);
        for(size_t i = 0; i < 8; i++) {
            if(p0.block[i] != g_tag.page0[i]) {
                fprintf(
                    stderr,
                    "Mismatch bitrate=%u block=%zu got=0x%08X exp=0x%08X\n",
                    bitrates[b],
                    i,
                    p0.block[i],
                    g_tag.page0[i]);
            }
            assert(p0.block[i] == g_tag.page0[i]);
        }

        assert(t5577_read_page(&p1, 1, false, 0));
        assert(p1.mask == 0x0FU);
        for(size_t i = 0; i < 4; i++) {
            assert(p1.block[i] == g_tag.page1[i]);
        }
    }
    printf("  [OK] test_read_unprotected_all_bitrates\n");
}

static void test_read_with_sequence_terminator(void) {
    virtual_tag_reset(256);
    g_tag.seq_terminator = true;
    g_tag.page0[0] = 0x00148048U; // ST_TERMINATOR set
    g_tag.page0[1] = 0x11223344U;

    uint32_t val = 0;
    assert(t5577_read_block(0, 0, false, 0, &val));
    assert(val == 0x00148048U);
    assert(t5577_read_block(0, 1, false, 0, &val));
    assert(val == 0x11223344U);
    printf("  [OK] test_read_with_sequence_terminator\n");
}

static void test_read_password_protected(void) {
    virtual_tag_reset(256);
    g_tag.page0[0] = 0x00148050U; // LFRFID_T5577_PWD set
    g_tag.page0[1] = 0xAABBCCDDU;
    g_tag.page0[7] = 0x19920427U;

    uint32_t val = 0;
    // Without password -> must fail
    assert(!t5577_read_block(0, 0, false, 0, &val));
    // Wrong password -> must fail
    assert(!t5577_read_block(0, 0, true, 0xDEADBEEFU, &val));
    // Correct password -> must succeed
    assert(t5577_read_block(0, 0, true, 0x19920427U, &val));
    assert(val == 0x00148050U);
    assert(t5577_read_block(0, 1, true, 0x19920427U, &val));
    assert(val == 0xAABBCCDDU);
    printf("  [OK] test_read_password_protected\n");
}

static void test_read_invalid_args_and_noise(void) {
    virtual_tag_reset(256);
    uint32_t val = 0;
    assert(!t5577_read_block(2, 0, false, 0, &val));
    assert(!t5577_read_block(0, 8, false, 0, &val));
    assert(!t5577_read_block(1, 4, false, 0, &val));
    assert(!t5577_read_block(0, 0, false, 0, NULL));
    assert(!t5577_read_page(NULL, 0, false, 0));

    g_tag.inject_noise = true;
    assert(!t5577_read_block(0, 0, false, 0, &val));

    g_tag.inject_noise = false;
    g_tag.present = false;
    assert(!t5577_read_block(0, 0, false, 0, &val));
    printf("  [OK] test_read_invalid_args_and_noise\n");
}

static void test_dump_save_load_write_restore_roundtrip(void) {
    char tmp_path[] = "/tmp/test_t5577_dump_XXXXXX";
    int fd = mkstemp(tmp_path);
    assert(fd >= 0);
    close(fd);

    // 1. Read from source virtual T5577 tag
    virtual_tag_reset(256);
    g_tag.page0[0] = 0x00148040U;
    g_tag.page0[1] = 0xFF801234U;
    g_tag.page0[2] = 0x56789ABCU;
    g_tag.page0[3] = 0x01020304U;
    g_tag.page0[4] = 0x05060708U;
    g_tag.page0[5] = 0x090A0B0CU;
    g_tag.page0[6] = 0x0D0E0F10U;
    g_tag.page0[7] = 0x00000000U;
    g_tag.page1[0] = 0x11111111U;
    g_tag.page1[1] = 0xE015ABCDU;
    g_tag.page1[2] = 0x22222222U;
    g_tag.page1[3] = 0x33333333U;

    LfRfidT5577Dump src_dump;
    lfrfid_t5577_dump_reset(&src_dump);
    assert(t5577_read_page(&src_dump.page[0], 0, false, 0));
    assert(t5577_read_page(&src_dump.page[1], 1, false, 0));
    assert(lfrfid_t5577_dump_has_block0(&src_dump));
    assert(lfrfid_t5577_dump_valid_block_count(&src_dump, 0) == 8);
    assert(lfrfid_t5577_dump_valid_block_count(&src_dump, 1) == 4);

    // 2. Format for display widget
    FuriString* rendered = furi_string_alloc();
    lfrfid_t5577_dump_format(&src_dump, rendered);
    assert(strstr(furi_string_get_cstr(rendered), "B0: 00148040") != NULL);
    assert(strstr(furi_string_get_cstr(rendered), "B1: E015ABCD") != NULL);
    furi_string_free(rendered);

    // 3. Save to Flipper Format file and reload
    assert(lfrfid_t5577_dump_save(&src_dump, tmp_path));

    LfRfidT5577Dump loaded;
    lfrfid_t5577_dump_reset(&loaded);
    assert(lfrfid_t5577_dump_load(&loaded, tmp_path));
    assert(loaded.page[0].mask == 0xFFU);
    assert(loaded.page[1].mask == 0x0FU);
    for(size_t i = 0; i < 8; i++) {
        assert(loaded.page[0].block[i] == src_dump.page[0].block[i]);
    }
    for(size_t i = 0; i < 4; i++) {
        assert(loaded.page[1].block[i] == src_dump.page[1].block[i]);
    }

    // 4. Write reloaded dump onto a blank target T5577 tag via t5577_write_with_mask
    virtual_tag_reset(256);
    t5577_write_with_mask(&loaded.page[1], 1, false, 0);
    LFRFIDT5577 p0_data = loaded.page[0];
    p0_data.mask &= 0xFEU;
    t5577_write_with_mask(&p0_data, 0, false, 0);
    LFRFIDT5577 p0_cfg = loaded.page[0];
    p0_cfg.mask = 0x01U;
    t5577_write_with_mask(&p0_cfg, 0, false, 0);

    // Guardrail: lock_bit MUST NEVER be set on any write frame!
    assert(g_tag.write_frames == 12);
    assert(g_tag.lock_bits_set == 0);

    // 5. Verify by re-reading the target tag
    LFRFIDT5577 verify_p0 = {0};
    LFRFIDT5577 verify_p1 = {0};
    assert(t5577_read_page(&verify_p0, 0, false, 0));
    assert(t5577_read_page(&verify_p1, 1, false, 0));
    for(size_t i = 0; i < 8; i++) {
        assert(verify_p0.block[i] == src_dump.page[0].block[i]);
    }
    for(size_t i = 0; i < 4; i++) {
        assert(verify_p1.block[i] == src_dump.page[1].block[i]);
    }

    unlink(tmp_path);
    printf("  [OK] test_dump_save_load_write_restore_roundtrip\n");
}

static void test_dump_load_validation_rejects_malformed(void) {
    char tmp_path[] = "/tmp/test_t5577_bad_XXXXXX";
    int fd = mkstemp(tmp_path);
    assert(fd >= 0);
    close(fd);

    LfRfidT5577Dump dump;

    // Case 1: Wrong filetype
    FILE* f = fopen(tmp_path, "wb");
    fprintf(f, "Filetype: Flipper RFID key\nVersion: 1\n");
    fclose(f);
    assert(!lfrfid_t5577_dump_load(&dump, tmp_path));

    // Case 2: Invalid Page 1 mask (upper nibble set)
    f = fopen(tmp_path, "wb");
    fprintf(
        f,
        "Filetype: Flipper T5577 Dump\nVersion: 1\n"
        "Page 0 Mask: 01\nBlock 0-0: 00 14 80 40\n"
        "Page 1 Mask: F0\n");
    fclose(f);
    assert(!lfrfid_t5577_dump_load(&dump, tmp_path));

    // Case 3: Truncated block (only 3 bytes instead of 4)
    f = fopen(tmp_path, "wb");
    fprintf(
        f,
        "Filetype: Flipper T5577 Dump\nVersion: 1\n"
        "Page 0 Mask: 01\nBlock 0-0: 00 14 80\n"
        "Page 1 Mask: 00\n");
    fclose(f);
    assert(!lfrfid_t5577_dump_load(&dump, tmp_path));

    // Case 4: Both masks 0 (empty dump)
    f = fopen(tmp_path, "wb");
    fprintf(
        f,
        "Filetype: Flipper T5577 Dump\nVersion: 1\n"
        "Page 0 Mask: 00\nPage 1 Mask: 00\n");
    fclose(f);
    assert(!lfrfid_t5577_dump_load(&dump, tmp_path));

    unlink(tmp_path);
    printf("  [OK] test_dump_load_validation_rejects_malformed\n");
}

int main(void) {
    printf("Running T5577 dump host tests...\n");
    test_read_unprotected_all_bitrates();
    test_read_with_sequence_terminator();
    test_read_password_protected();
    test_read_invalid_args_and_noise();
    test_dump_save_load_write_restore_roundtrip();
    test_dump_load_validation_rejects_malformed();
    printf("All T5577 dump host tests passed!\n");
    return 0;
}

#include "t5577_dump.h"

#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <lib/bit_lib/bit_lib.h>
#include <stdio.h>
#include <string.h>

#define LFRFID_T5577_PAGE1_VALID_MASK 0x0FU

void lfrfid_t5577_dump_reset(LfRfidT5577Dump* dump) {
    furi_check(dump);
    memset(dump, 0, sizeof(*dump));
    dump->page[0].blocks_to_write = T5577_BLOCKS_IN_PAGE_0;
    dump->page[1].blocks_to_write = T5577_BLOCKS_IN_PAGE_1;
}

bool lfrfid_t5577_dump_has_block0(const LfRfidT5577Dump* dump) {
    furi_check(dump);
    return (dump->page[0].mask & 0x01U) != 0;
}

uint8_t lfrfid_t5577_dump_valid_block_count(const LfRfidT5577Dump* dump, uint8_t page) {
    furi_check(dump);
    if(page > 1) return 0;

    uint8_t total = (page == 0) ? T5577_BLOCKS_IN_PAGE_0 : T5577_BLOCKS_IN_PAGE_1;
    uint8_t count = 0;
    for(uint8_t i = 0; i < total; i++) {
        if(dump->page[page].mask & (1U << i)) {
            count++;
        }
    }
    return count;
}

bool lfrfid_t5577_dump_save(const LfRfidT5577Dump* dump, const char* filename) {
    furi_check(dump);
    furi_check(filename);

    uint8_t page0_mask = dump->page[0].mask;
    uint8_t page1_mask = dump->page[1].mask & LFRFID_T5577_PAGE1_VALID_MASK;
    if((page0_mask | page1_mask) == 0) return false;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* file = flipper_format_file_alloc(storage);
    bool result = false;

    do {
        if(!flipper_format_file_open_always(file, filename)) break;
        if(!flipper_format_write_header_cstr(
               file, LFRFID_T5577_DUMP_FILETYPE, LFRFID_T5577_DUMP_VERSION))
            break;

        if(!flipper_format_write_comment_cstr(
               file, "Page 0: blocks 0..7 (block 0 is config, block 7 is password if PWD set)"))
            break;
        if(!flipper_format_write_hex(file, "Page 0 Mask", &page0_mask, 1)) break;

        bool blocks_ok = true;
        char key[16];
        uint8_t raw[4];

        for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_0; i++) {
            snprintf(key, sizeof(key), "Block 0-%u", i);
            uint32_t val = (page0_mask & (1U << i)) ? dump->page[0].block[i] : 0;
            bit_lib_num_to_bytes_be(val, 4, raw);
            if(!flipper_format_write_hex(file, key, raw, sizeof(raw))) {
                blocks_ok = false;
                break;
            }
        }
        if(!blocks_ok) break;

        if(!flipper_format_write_comment_cstr(
               file, "Page 1: blocks 0..3 (traceability / manufacturer data)"))
            break;
        if(!flipper_format_write_hex(file, "Page 1 Mask", &page1_mask, 1)) break;

        for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_1; i++) {
            snprintf(key, sizeof(key), "Block 1-%u", i);
            uint32_t val = (page1_mask & (1U << i)) ? dump->page[1].block[i] : 0;
            bit_lib_num_to_bytes_be(val, 4, raw);
            if(!flipper_format_write_hex(file, key, raw, sizeof(raw))) {
                blocks_ok = false;
                break;
            }
        }
        if(!blocks_ok) break;

        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);
    return result;
}

bool lfrfid_t5577_dump_load(LfRfidT5577Dump* dump, const char* filename) {
    furi_check(dump);
    furi_check(filename);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* file = flipper_format_file_alloc(storage);
    FuriString* filetype = furi_string_alloc();
    LfRfidT5577Dump parsed;
    lfrfid_t5577_dump_reset(&parsed);
    bool result = false;

    do {
        if(!flipper_format_file_open_existing(file, filename)) break;

        uint32_t version = 0;
        if(!flipper_format_read_header(file, filetype, &version)) break;
        if(furi_string_cmp_str(filetype, LFRFID_T5577_DUMP_FILETYPE) != 0) break;
        if(version != LFRFID_T5577_DUMP_VERSION) break;

        uint8_t page0_mask = 0;
        uint8_t page1_mask = 0;
        if(!flipper_format_read_hex(file, "Page 0 Mask", &page0_mask, 1)) break;

        char key[16];
        uint8_t raw[4];
        bool blocks_ok = true;

        for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_0; i++) {
            if(!(page0_mask & (1U << i))) continue;
            snprintf(key, sizeof(key), "Block 0-%u", i);
            if(!flipper_format_read_hex(file, key, raw, sizeof(raw))) {
                blocks_ok = false;
                break;
            }
            parsed.page[0].block[i] = (uint32_t)bit_lib_bytes_to_num_be(raw, sizeof(raw));
        }
        if(!blocks_ok) break;

        if(!flipper_format_read_hex(file, "Page 1 Mask", &page1_mask, 1)) break;
        if((page1_mask & ~LFRFID_T5577_PAGE1_VALID_MASK) != 0) break;

        for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_1; i++) {
            if(!(page1_mask & (1U << i))) continue;
            snprintf(key, sizeof(key), "Block 1-%u", i);
            if(!flipper_format_read_hex(file, key, raw, sizeof(raw))) {
                blocks_ok = false;
                break;
            }
            parsed.page[1].block[i] = (uint32_t)bit_lib_bytes_to_num_be(raw, sizeof(raw));
        }
        if(!blocks_ok) break;

        if((page0_mask | page1_mask) == 0) break;

        parsed.page[0].mask = page0_mask;
        parsed.page[1].mask = page1_mask;
        *dump = parsed;
        result = true;
    } while(false);

    furi_string_free(filetype);
    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);
    return result;
}

void lfrfid_t5577_dump_format(const LfRfidT5577Dump* dump, FuriString* out) {
    furi_check(dump);
    furi_check(out);

    furi_string_printf(out, "\e#T5577 Page 0\n");
    for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_0; i++) {
        if(dump->page[0].mask & (1U << i)) {
            furi_string_cat_printf(out, "B%u: %08lX\n", i, (unsigned long)dump->page[0].block[i]);
        } else {
            furi_string_cat_printf(out, "B%u: --\n", i);
        }
    }

    furi_string_cat_printf(out, "\e#T5577 Page 1\n");
    for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_1; i++) {
        if(dump->page[1].mask & (1U << i)) {
            furi_string_cat_printf(out, "B%u: %08lX\n", i, (unsigned long)dump->page[1].block[i]);
        } else {
            furi_string_cat_printf(out, "B%u: --\n", i);
        }
    }
}

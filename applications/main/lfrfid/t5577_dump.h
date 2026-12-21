#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <furi.h>
#include <lib/lfrfid/tools/t5577.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LFRFID_APP_T5577_DUMP_EXTENSION ".t5577"
#define LFRFID_T5577_DUMP_FILETYPE      "Flipper T5577 Dump"
#define LFRFID_T5577_DUMP_VERSION       1U

typedef struct {
    LFRFIDT5577 page[2];
    bool with_password;
    uint32_t password;
} LfRfidT5577Dump;

void lfrfid_t5577_dump_reset(LfRfidT5577Dump* dump);

bool lfrfid_t5577_dump_save(const LfRfidT5577Dump* dump, const char* filename);

bool lfrfid_t5577_dump_load(LfRfidT5577Dump* dump, const char* filename);

bool lfrfid_t5577_dump_has_block0(const LfRfidT5577Dump* dump);

uint8_t lfrfid_t5577_dump_valid_block_count(const LfRfidT5577Dump* dump, uint8_t page);

void lfrfid_t5577_dump_format(const LfRfidT5577Dump* dump, FuriString* out);

#ifdef __cplusplus
}
#endif

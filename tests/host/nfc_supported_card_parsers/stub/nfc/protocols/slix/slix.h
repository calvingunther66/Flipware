#pragma once

#include <stdint.h>
#include <lib/toolbox/simple_array.h>

#define SLIX_BLOCK_SIZE (4U)

typedef struct {
    uint8_t block_size;
    uint16_t block_count;
    SimpleArray* block_data;
} Iso15693_3Data;

uint8_t iso15693_3_get_block_size(const Iso15693_3Data* data);
uint16_t iso15693_3_get_block_count(const Iso15693_3Data* data);

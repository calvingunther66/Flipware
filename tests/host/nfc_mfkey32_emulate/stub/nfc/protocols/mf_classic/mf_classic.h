#pragma once

#include <furi.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef enum {
    MfClassicKeyTypeA,
    MfClassicKeyTypeB,
} MfClassicKeyType;

typedef struct {
    uint8_t data[4];
} MfClassicNt;

typedef struct {
    uint8_t data[4];
} MfClassicNr;

typedef struct {
    uint8_t data[4];
} MfClassicAr;

typedef struct {
    uint8_t block_num;
    MfClassicKeyType key_type;
    MfClassicNt nt;
    MfClassicNr nr;
    MfClassicAr ar;
} MfClassicAuthContext;

uint8_t mf_classic_get_sector_by_block(uint8_t block_num);

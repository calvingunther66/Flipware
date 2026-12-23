#pragma once

#include <stdint.h>
#include <stddef.h>

#define MF_ULTRALIGHT_PAGE_SIZE    (4U)
#define MF_ULTRALIGHT_MAX_PAGE_NUM (510U)

typedef enum {
    MfUltralightTypeOrigin,
    MfUltralightTypeNTAG203,
    MfUltralightTypeMfulC,
    MfUltralightTypeUL11,
    MfUltralightTypeUL21,
    MfUltralightTypeNTAG213,
    MfUltralightTypeNTAG215,
    MfUltralightTypeNTAG216,
    MfUltralightTypeNTAGI2C1K,
    MfUltralightTypeNTAGI2C2K,
    MfUltralightTypeNTAGI2CPlus1K,
    MfUltralightTypeNTAGI2CPlus2K,
} MfUltralightType;

typedef struct {
    uint8_t data[MF_ULTRALIGHT_PAGE_SIZE];
} MfUltralightPage;

typedef struct {
    MfUltralightType type;
    MfUltralightPage page[MF_ULTRALIGHT_MAX_PAGE_NUM];
} MfUltralightData;

uint16_t mf_ultralight_get_pages_total(MfUltralightType type);

#pragma once

#include "custom_btn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROG_MODE_OFF              (0U)
#define PROG_MODE_KEELOQ_BFT       (1U)
#define PROG_MODE_KEELOQ_APRIMATIC (2U)
#define PROG_MODE_KEELOQ_DEA_MIO   (3U)

typedef uint8_t ProgMode;

extern const SubGhzCustomBtnMap subghz_custom_btn_map_1_2_4_8[4];
extern const SubGhzCustomBtnMap subghz_custom_btn_map_1_2_4_8_3[5];

void subghz_custom_btn_set_prog_mode(ProgMode prog_mode);

ProgMode subghz_custom_btn_get_prog_mode(void);

uint8_t subghz_custom_btn_remap(const SubGhzCustomBtnMap* table, size_t count);

uint8_t subghz_custom_btn_remap_ext(
    const SubGhzCustomBtnMap* table,
    size_t count,
    const uint8_t fallback[4],
    uint8_t dynamic_placeholder,
    uint8_t dynamic_value);

#ifdef __cplusplus
}
#endif

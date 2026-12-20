#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Default btn ID
#define SUBGHZ_CUSTOM_BTN_OK    (0U)
#define SUBGHZ_CUSTOM_BTN_UP    (1U)
#define SUBGHZ_CUSTOM_BTN_DOWN  (2U)
#define SUBGHZ_CUSTOM_BTN_LEFT  (3U)
#define SUBGHZ_CUSTOM_BTN_RIGHT (4U)

typedef struct {
    uint8_t original;
    uint8_t map[4]; // UP, DOWN, LEFT, RIGHT
} SubGhzCustomBtnMap;

bool subghz_custom_btn_set(uint8_t btn_id);

uint8_t subghz_custom_btn_get(void);

uint8_t subghz_custom_btn_get_original(void);

void subghz_custom_btn_set_original(uint8_t btn_code);

void subghz_custom_btn_set_max(uint8_t b);

void subghz_custom_btns_reset(void);

bool subghz_custom_btn_is_allowed(void);

static inline uint8_t
    subghz_custom_btn_remap_inline(const SubGhzCustomBtnMap* table, size_t count) {
    uint8_t custom_btn_id = subghz_custom_btn_get();
    uint8_t original_btn_code = subghz_custom_btn_get_original();

    if((custom_btn_id >= SUBGHZ_CUSTOM_BTN_UP) && (custom_btn_id <= SUBGHZ_CUSTOM_BTN_RIGHT)) {
        uint8_t dir = custom_btn_id - SUBGHZ_CUSTOM_BTN_UP;
        for(size_t i = 0; i < count; i++) {
            if(table[i].original == original_btn_code) {
                return table[i].map[dir];
            }
        }
    }

    return original_btn_code;
}

#ifdef __cplusplus
}
#endif

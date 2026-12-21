#include "custom_btn_i.h"

static uint8_t custom_btn_id = SUBGHZ_CUSTOM_BTN_OK;
static uint8_t custom_btn_original = 0;
static uint8_t custom_btn_max_btns = 0;
static uint8_t controller_programming_mode = PROG_MODE_OFF;

bool subghz_custom_btn_set(uint8_t btn_id) {
    if(btn_id > custom_btn_max_btns) {
        custom_btn_id = SUBGHZ_CUSTOM_BTN_OK;
        return false;
    } else {
        custom_btn_id = btn_id;
        return true;
    }
}

uint8_t subghz_custom_btn_get(void) {
    return custom_btn_id;
}

void subghz_custom_btn_set_original(uint8_t btn_code) {
    custom_btn_original = btn_code;
}

uint8_t subghz_custom_btn_get_original(void) {
    return custom_btn_original;
}

void subghz_custom_btn_set_max(uint8_t b) {
    custom_btn_max_btns = b;
}

void subghz_custom_btns_reset(void) {
    custom_btn_original = 0;
    custom_btn_max_btns = 0;
    controller_programming_mode = PROG_MODE_OFF;
    custom_btn_id = SUBGHZ_CUSTOM_BTN_OK;
}

bool subghz_custom_btn_is_allowed(void) {
    return custom_btn_max_btns != 0;
}

void subghz_custom_btn_set_prog_mode(ProgMode prog_mode) {
    controller_programming_mode = prog_mode;
}

ProgMode subghz_custom_btn_get_prog_mode(void) {
    return controller_programming_mode;
}

const SubGhzCustomBtnMap subghz_custom_btn_map_1_2_4_8[4] = {
    {0x1, {0x2, 0x4, 0x8, 0x1}},
    {0x2, {0x1, 0x4, 0x8, 0x2}},
    {0x4, {0x1, 0x2, 0x8, 0x4}},
    {0x8, {0x1, 0x4, 0x2, 0x8}},
};

const SubGhzCustomBtnMap subghz_custom_btn_map_1_2_4_8_3[5] = {
    {0x1, {0x2, 0x4, 0x8, 0x3}},
    {0x2, {0x1, 0x4, 0x8, 0x3}},
    {0x4, {0x1, 0x2, 0x8, 0x3}},
    {0x8, {0x1, 0x4, 0x2, 0x3}},
    {0x3, {0x1, 0x4, 0x8, 0x2}},
};

uint8_t subghz_custom_btn_remap_ext(
    const SubGhzCustomBtnMap* table,
    size_t count,
    const uint8_t fallback[4],
    uint8_t dynamic_placeholder,
    uint8_t dynamic_value) {
    uint8_t custom_btn_id = subghz_custom_btn_get();
    uint8_t original_btn_code = subghz_custom_btn_get_original();

    if((custom_btn_id < SUBGHZ_CUSTOM_BTN_UP) || (custom_btn_id > SUBGHZ_CUSTOM_BTN_RIGHT)) {
        return original_btn_code;
    }

    uint8_t dir = custom_btn_id - SUBGHZ_CUSTOM_BTN_UP;
    uint8_t btn = original_btn_code;
    bool mapped = false;

    for(size_t i = 0; i < count; i++) {
        if(table[i].original == original_btn_code) {
            btn = table[i].map[dir];
            mapped = true;
            break;
        }
    }

    if(!mapped) {
        if(!fallback) {
            return original_btn_code;
        }
        btn = fallback[dir];
    }

    if(btn == dynamic_placeholder) {
        btn = dynamic_value;
    }

    return btn;
}

uint8_t subghz_custom_btn_remap(const SubGhzCustomBtnMap* table, size_t count) {
    return subghz_custom_btn_remap_ext(table, count, NULL, 0, 0);
}

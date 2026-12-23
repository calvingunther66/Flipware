#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool cnt_is_available;
    bool cnt_need_override;
    uint8_t cnt_length_bit;
    uint32_t current_cnt;
    uint32_t new_cnt;
    bool btn_is_available;
    bool btn_need_override;
    uint8_t btn_length_bit;
    uint8_t current_btn;
    uint8_t new_btn;
    bool endless_tx;
} SubGhzBlockGenericGlobal;

extern SubGhzBlockGenericGlobal subghz_block_generic_global;
void subghz_block_generic_global_reset(void* p);
void subghz_block_generic_global_counter_override_set(uint32_t counter);
void subghz_block_generic_global_button_override_set(uint8_t button);

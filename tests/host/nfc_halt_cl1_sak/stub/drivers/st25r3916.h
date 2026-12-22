#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <furi_hal_spi.h>
#include "st25r3916_reg.h"

void st25r3916_write_reg(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t val);
void st25r3916_change_reg_bits(
    const FuriHalSpiBusHandle* handle,
    uint8_t reg,
    uint8_t mask,
    uint8_t val);
void st25r3916_set_reg_bits(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t mask);
void st25r3916_clear_reg_bits(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t mask);
void st25r3916_direct_cmd(const FuriHalSpiBusHandle* handle, uint8_t cmd);
uint32_t st25r3916_get_irq(const FuriHalSpiBusHandle* handle);
void st25r3916_mask_irq(const FuriHalSpiBusHandle* handle, uint32_t mask);
void st25r3916_write_fifo(const FuriHalSpiBusHandle* handle, const uint8_t* data, size_t bits);
void st25r3916_write_pta_mem(const FuriHalSpiBusHandle* handle, const uint8_t* data, size_t size);

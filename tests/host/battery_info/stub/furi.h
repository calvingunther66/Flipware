#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define furi_assert(x) assert(x)
#define furi_check(x)  assert(x)
#define UNUSED(x)      ((void)(x))
#define ABS(x)         ((x) < 0 ? -(x) : (x))

uint32_t furi_get_tick(void);
uint32_t furi_kernel_get_tick_frequency(void);
int host_arm_snprintf(char* buf, size_t size, const char* fmt, ...);

#define snprintf host_arm_snprintf

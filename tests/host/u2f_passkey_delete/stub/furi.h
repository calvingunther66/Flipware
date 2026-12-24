#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)     ((void)(x))
#define furi_check(x) assert(x)

typedef struct FuriTimer FuriTimer;
typedef struct FuriEventFlag FuriEventFlag;

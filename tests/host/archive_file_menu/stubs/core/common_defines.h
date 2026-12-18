#pragma once
#include <stddef.h>
#include <stdint.h>

#ifndef CLAMP
#define CLAMP(x, upper, lower) ((x) > (upper) ? (upper) : ((x) < (lower) ? (lower) : (x)))
#endif

#ifndef COUNT_OF
#define COUNT_OF(x) (sizeof(x) / sizeof((x)[0]))
#endif

#pragma once
#include_next <core/common_defines.h>

#ifndef UNUSED
#define UNUSED(x) ((void)(x))
#endif

#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif

#ifndef CLAMP
#define CLAMP(x, upper, lower) (((x) > (upper)) ? (upper) : (((x) < (lower)) ? (lower) : (x)))
#endif

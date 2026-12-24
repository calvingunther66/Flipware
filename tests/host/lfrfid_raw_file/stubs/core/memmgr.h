#pragma once
#include <stddef.h>
#include <stdlib.h>

void* test_lfrfid_malloc(size_t size);
#define malloc(size) test_lfrfid_malloc(size)

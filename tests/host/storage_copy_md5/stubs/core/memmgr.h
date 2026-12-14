#pragma once
#include <stddef.h>
#include <stdlib.h>

void* host_tracked_malloc(size_t size);
#define malloc(size) host_tracked_malloc(size)

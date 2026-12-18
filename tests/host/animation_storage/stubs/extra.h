#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef ROUND_UP_TO
#define ROUND_UP_TO(a, b) (((a) + (b) - 1) / (b))
#endif

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

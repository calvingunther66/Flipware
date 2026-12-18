#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/string.h>

bool args_read_string_and_trim(FuriString* args, FuriString* word);
bool args_read_hex_bytes(FuriString* args, uint8_t* bytes, size_t bytes_count);

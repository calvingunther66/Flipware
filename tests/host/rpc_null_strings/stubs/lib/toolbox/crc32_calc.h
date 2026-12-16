#pragma once
#include <storage/storage.h>

typedef void (*Crc32CalcProgressCallback)(uint8_t progress, void* context);

uint32_t crc32_calc_file(File* file, Crc32CalcProgressCallback cb, void* context);

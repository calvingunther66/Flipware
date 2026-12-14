#pragma once
#include <furi.h>
typedef struct CompressIcon CompressIcon;
CompressIcon* compress_icon_alloc(size_t size);
void compress_icon_free(CompressIcon* instance);
void compress_icon_decode(CompressIcon* instance, const uint8_t* icon_data, uint8_t** decoded_buff);

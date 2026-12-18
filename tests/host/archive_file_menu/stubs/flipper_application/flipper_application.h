#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <furi.h>
#include <storage/storage.h>

bool flipper_application_load_name_and_icon(
    FuriString* path,
    Storage* storage,
    uint8_t** icon_ptr,
    FuriString* item_name);

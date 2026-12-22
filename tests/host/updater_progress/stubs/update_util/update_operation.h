#pragma once

#include <furi.h>
#include <storage/storage.h>

#define UPDATE_OPERATION_MIN_MANIFEST_VERSION 2

bool update_operation_get_current_package_manifest_path(Storage* storage, FuriString* out_path);

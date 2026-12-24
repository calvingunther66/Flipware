#pragma once

#include <furi.h>

#define RECORD_STORAGE "storage"
#define EXT_PATH(path) "/ext/" path

typedef struct Storage Storage;

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

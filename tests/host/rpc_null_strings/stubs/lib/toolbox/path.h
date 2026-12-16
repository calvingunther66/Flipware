#pragma once
#include <furi.h>

void path_append(FuriString* path, const char* suffix);
void path_concat(const char* path_a, const char* path_b, FuriString* out_path);
void path_extract_dirname(const char* path, FuriString* dirname);

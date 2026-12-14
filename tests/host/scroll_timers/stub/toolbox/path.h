#pragma once
#include <furi.h>
#include <stdbool.h>
void path_extract_filename(FuriString* path, FuriString* filename, bool trim_ext);
void path_extract_basename(const char* path, FuriString* basename);
void path_concat(const char* path_first, const char* path_second, FuriString* out_path);

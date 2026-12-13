#pragma once
#include <core/string.h>

static inline void path_extract_filename(FuriString* path, FuriString* filename, bool trim_ext) {
    (void)trim_ext;
    size_t pos = furi_string_search_rchar(path, '/');
    if(pos != FURI_STRING_FAILURE) {
        furi_string_set_str(filename, furi_string_get_cstr(path) + pos + 1);
    } else {
        furi_string_set(filename, path);
    }
}

static inline void path_extract_basename(const char* path, FuriString* basename) {
    const char* slash = strrchr(path, '/');
    furi_string_set_str(basename, slash ? slash + 1 : path);
}

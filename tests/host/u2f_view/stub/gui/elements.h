#pragma once

#include <gui/view.h>

typedef struct FuriString FuriString;

FuriString* furi_string_alloc_set_str(const char* str);
const char* furi_string_get_cstr(const FuriString* str);
void furi_string_free(FuriString* str);

void elements_button_left(Canvas* canvas, const char* str);
void elements_button_center(Canvas* canvas, const char* str);
void elements_button_right(Canvas* canvas, const char* str);
void elements_string_fit_width(Canvas* canvas, FuriString* string, size_t width);

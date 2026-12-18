#pragma once
#include_next <gui/gui_i.h>
#include <stdbool.h>

bool furi_thread_join(FuriThread* thread);
void furi_thread_free(FuriThread* thread);

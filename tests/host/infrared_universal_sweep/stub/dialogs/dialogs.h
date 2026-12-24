#pragma once

#include <assets_icons.h>
#include <core/string.h>
#include <stdbool.h>

typedef struct DialogsApp DialogsApp;

typedef struct {
    const char* extension;
    const Icon* icon;
    const char* base_path;
    bool skip_assets;
} DialogsFileBrowserOptions;

void dialog_file_browser_set_basic_options(
    DialogsFileBrowserOptions* options,
    const char* extension,
    const Icon* icon);
bool dialog_file_browser_show(
    DialogsApp* dialogs,
    FuriString* result_path,
    FuriString* path,
    const DialogsFileBrowserOptions* options);

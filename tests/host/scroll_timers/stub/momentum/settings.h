#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MenuStyleList,
    MenuStyleWii,
    MenuStyleDsi,
    MenuStylePs4,
    MenuStyleVertical,
    MenuStyleC64,
    MenuStyleCompact,
    MenuStyleMNTM,
    MenuStyleCoverFlow,
    MenuStyleGrid,
    MenuStyleMacintosh,
    MenuStyle3D,
    MenuStyleTerminal,
    MenuStyleEurocorp,
    MenuStyleCount,
} MenuStyle;

typedef enum {
    BrowserPathOff,
    BrowserPathBrief,
    BrowserPathCurrent,
    BrowserPathFull,
} BrowserPathMode;

typedef struct {
    bool scroll_marquee;
    bool dark_mode;
    bool popup_overlay;
    bool sort_dirs_first;
    MenuStyle menu_style;
    BrowserPathMode browser_path_mode;
} MomentumSettings;

extern MomentumSettings momentum_settings;

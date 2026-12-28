#pragma once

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

typedef struct {
    MenuStyle menu_style;
} MomentumSettings;

extern MomentumSettings momentum_settings;

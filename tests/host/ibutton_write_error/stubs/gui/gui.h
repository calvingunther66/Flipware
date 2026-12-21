#pragma once
#include <furi.h>
typedef struct Gui Gui;
typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter
} Align;
typedef enum {
    FontPrimary,
    FontSecondary
} Font;
typedef enum {
    GuiButtonTypeLeft,
    GuiButtonTypeCenter,
    GuiButtonTypeRight
} GuiButtonType;
typedef enum {
    InputTypePress,
    InputTypeRelease,
    InputTypeShort,
    InputTypeLong
} InputType;

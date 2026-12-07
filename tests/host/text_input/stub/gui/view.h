// Test stub for <gui/view.h>, <gui/canvas.h> and <input/input.h>: only what
// applications/services/gui/modules/text_input.c uses, with no hardware behind it.
// The drawing calls are defined in test_text_input.c.
#pragma once
#include <furi.h>

#ifndef CLAMP
#define CLAMP(x, upper, lower) (MIN(upper, MAX(x, lower)))
#endif

typedef enum {
    ColorWhite = 0x00,
    ColorBlack = 0x01,
    ColorXOR = 0x02,
} Color;

typedef enum {
    FontPrimary,
    FontSecondary,
    FontKeyboard,
    FontBigNumbers,
} Font;

typedef struct Canvas Canvas;
typedef struct Icon Icon;

typedef enum {
    InputKeyUp,
    InputKeyDown,
    InputKeyRight,
    InputKeyLeft,
    InputKeyOk,
    InputKeyBack,
    InputKeyMAX,
} InputKey;

typedef enum {
    InputTypePress,
    InputTypeRelease,
    InputTypeShort,
    InputTypeLong,
    InputTypeRepeat,
    InputTypeMAX,
} InputType;

typedef struct {
    uint32_t sequence;
    InputKey key;
    InputType type;
} InputEvent;

size_t canvas_width(const Canvas* canvas);
void canvas_clear(Canvas* canvas);
void canvas_set_color(Canvas* canvas, Color color);
void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str);
uint16_t canvas_string_width(Canvas* canvas, const char* str);
void canvas_draw_glyph(Canvas* canvas, int32_t x, int32_t y, uint16_t ch);
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon);
void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height);
void canvas_draw_rframe(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height,
    size_t radius);

typedef struct View View;
typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
/* Copied from input/input.h */

typedef enum {
    AsciiValueNUL = 0x00, // NULL
    _AsciiValueSOH = 0x01, // Start of Heading
    _AsciiValueSTX = 0x02, // Start of Text
    _AsciiValueETX = 0x03, // End of Text
    _AsciiValueEOT = 0x04, // End of Transmission
    _AsciiValueENQ = 0x05, // Enquiry
    _AsciiValueACK = 0x06, // Acknowledgement
    _AsciiValueBEL = 0x07, // Bell
    AsciiValueBS = 0x08, // Backspace
    _AsciiValueTAB = 0x09, // Horizontal Tab
    _AsciiValueLF = 0x0A, // Line Feed
    _AsciiValueVT = 0x0B, // Vertical Tab
    _AsciiValueFF = 0x0C, // Form Feed
    AsciiValueCR = 0x0D, // Carriage Return
    _AsciiValueSO = 0x0E, // Shift Out
    _AsciiValueSI = 0x0F, // Shift In
    _AsciiValueDLE = 0x10, // Data Link Escape
    AsciiValueDC1 = 0x11, // Device Control 1
    AsciiValueDC2 = 0x12, // Device Control 2
    AsciiValueDC3 = 0x13, // Device Control 3
    AsciiValueDC4 = 0x14, // Device Control 4
    _AsciiValueNAK = 0x15, // Negative Acknowledgement
    _AsciiValueSYN = 0x16, // Synchronous Idle
    _AsciiValueETB = 0x17, // End of Transmission Block
    _AsciiValueCAN = 0x18, // Cancel
    _AsciiValueEM = 0x19, // End of Medium
    _AsciiValueSUB = 0x1A, // Substitute
    AsciiValueESC = 0x1B, // Escape
    _AsciiValueSF = 0x1C, // File Separator
    _AsciiValueGS = 0x1D, // Group Separator
    _AsciiValueRS = 0x1E, // Record Separator
    _AsciiValueUS = 0x1F, // Unit Separator
    // Printable Ascii 0x20-0x7E
    _AsciiValueDEL = 0x7F, // Delete
} AsciiValue;

typedef struct {
    uint8_t value;
} AsciiEvent;

typedef bool (*ViewAsciiCallback)(AsciiEvent* event, void* context);
typedef enum {
    ViewModelTypeNone,
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

View* view_alloc(void);
void view_free(View* view);
void view_set_context(View* view, void* context);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_ascii_callback(View* view, ViewAsciiCallback callback);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

#define with_view_model(view, type, code, update) \
    {                                             \
        type = view_get_model(view);              \
        {code};                                   \
        view_commit_model(view, update);          \
    }

typedef struct FuriTimer FuriTimer;
typedef void (*FuriTimerCallback)(void* context);
typedef enum {
    FuriTimerTypeOnce,
    FuriTimerTypePeriodic,
} FuriTimerType;
FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context);
void furi_timer_free(FuriTimer* instance);
void furi_timer_start(FuriTimer* instance, uint32_t ticks);
void furi_timer_stop(FuriTimer* instance);
uint32_t furi_kernel_get_tick_frequency(void);

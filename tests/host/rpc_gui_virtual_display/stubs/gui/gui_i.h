#pragma once
#include <furi.h>

#define RECORD_GUI          "gui"
#define RECORD_INPUT_EVENTS "input_events"
#define RECORD_ASCII_EVENTS "ascii_events"

#define INPUT_SEQUENCE_SOURCE_SOFTWARE (1U)

#define FuriFlagWaitAny (0x00000000U)
#define FuriWaitForever (0xFFFFFFFFU)

typedef enum {
    InputKeyUp = 0,
    InputKeyDown,
    InputKeyRight,
    InputKeyLeft,
    InputKeyOk,
    InputKeyBack,
    InputKeyMAX,
} InputKey;

typedef enum {
    InputTypePress = 0,
    InputTypeRelease,
    InputTypeShort,
    InputTypeLong,
    InputTypeRepeat,
    InputTypeMAX,
} InputType;

typedef struct {
    InputKey key;
    InputType type;
    uint32_t sequence_source;
    uint32_t sequence_counter;
} InputEvent;

typedef struct {
    uint8_t value;
} AsciiEvent;

typedef enum {
    CanvasOrientationHorizontal = 0,
    CanvasOrientationHorizontalFlip,
    CanvasOrientationVertical,
    CanvasOrientationVerticalFlip,
} CanvasOrientation;

typedef enum {
    FontPrimary = 0,
} Font;

typedef enum {
    AlignCenter = 0,
} Align;

typedef enum {
    GuiLayerStatusBarLeft = 0,
    GuiLayerFullscreen,
} GuiLayer;

typedef struct Icon {
    uint8_t width;
    uint8_t height;
} Icon;

typedef struct Canvas {
    size_t width;
    size_t height;
} Canvas;

typedef struct ViewPort ViewPort;
typedef struct Gui {
    Canvas* canvas;
} Gui;

typedef struct FuriPubSub FuriPubSub;
typedef struct FuriThread FuriThread;
typedef void* FuriThreadId;

typedef int32_t (*FuriThreadCallback)(void* context);
typedef void (*ViewPortDrawCallback)(Canvas* canvas, void* context);
typedef void (*ViewPortInputCallback)(InputEvent* event, void* context);
typedef void (*GuiFramebufferCallback)(
    uint8_t* data,
    size_t size,
    CanvasOrientation orientation,
    void* context);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);
void furi_pubsub_publish(FuriPubSub* pubsub, void* message);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_start(FuriThread* thread);
FuriThreadId furi_thread_get_id(FuriThread* thread);
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);
void furi_thread_join(FuriThread* thread);
void furi_thread_free(FuriThread* thread);
uint32_t furi_get_tick(void);
void furi_delay_tick(uint32_t ticks);

size_t canvas_get_buffer_size(const Canvas* canvas);
void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str);
void canvas_draw_xbm(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t w,
    size_t h,
    const uint8_t* bitmap);
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon);
uint8_t icon_get_width(const Icon* icon);

ViewPort* view_port_alloc(void);
void view_port_free(ViewPort* view_port);
void view_port_set_width(ViewPort* view_port, uint8_t width);
void view_port_draw_callback_set(ViewPort* view_port, ViewPortDrawCallback callback, void* context);
void view_port_input_callback_set(
    ViewPort* view_port,
    ViewPortInputCallback callback,
    void* context);
void view_port_update(ViewPort* view_port);

void gui_add_view_port(Gui* gui, ViewPort* view_port, GuiLayer layer);
void gui_remove_view_port(Gui* gui, ViewPort* view_port);
size_t gui_get_framebuffer_size(Gui* gui);
void gui_add_framebuffer_callback(Gui* gui, GuiFramebufferCallback callback, void* context);
void gui_remove_framebuffer_callback(Gui* gui, GuiFramebufferCallback callback, void* context);

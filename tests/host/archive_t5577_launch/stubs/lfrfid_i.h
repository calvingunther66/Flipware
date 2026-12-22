#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <furi.h>
#include <gui/scene_manager.h>

#define T5577_BLOCKS_IN_PAGE_0 8
#define T5577_BLOCKS_IN_PAGE_1 4

typedef enum {
    GuiButtonTypeLeft,
    GuiButtonTypeCenter,
    GuiButtonTypeRight,
} GuiButtonType;

typedef enum {
    InputTypeShort,
} InputType;

typedef struct Widget Widget;
typedef struct Submenu Submenu;
typedef struct ViewDispatcher ViewDispatcher;
typedef struct NotificationApp NotificationApp;

typedef struct {
    int id;
} NotificationSequence;

extern const NotificationSequence sequence_set_green_255;
extern const NotificationSequence sequence_reset_green;

typedef void (*ButtonCallback)(GuiButtonType result, InputType type, void* context);
typedef void (*SubmenuItemCallback)(void* context, uint32_t index);

typedef struct {
    uint32_t block[8];
    uint8_t mask;
    uint8_t blocks_to_write;
} LFRFIDT5577;

typedef struct {
    LFRFIDT5577 page[2];
    bool with_password;
    uint32_t password;
} LfRfidT5577Dump;

typedef enum {
    LfRfidViewSubmenu,
    LfRfidViewWidget,
} LfRfidView;

typedef enum {
    LfRfidSceneExtraActions,
    LfRfidSceneT5577DumpMode,
    LfRfidSceneT5577Read,
    LfRfidSceneT5577DumpView,
    LfRfidSceneT5577SaveName,
    LfRfidSceneT5577WriteConfirm,
    LfRfidSceneT5577Write,
    LfRfidSceneEnterPassword,
    LfRfidSceneNum,
} LfRfidScene;

typedef struct {
    ViewDispatcher* view_dispatcher;
    NotificationApp* notifications;
    SceneManager* scene_manager;
    Widget* widget;
    Submenu* submenu;
    FuriString* file_name;
    LfRfidT5577Dump t5577_dump;
    bool t5577_dump_is_write;
} LfRfid;

void notification_message_block(NotificationApp* app, const NotificationSequence* seq);
void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id);
void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event);

void widget_add_text_scroll_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t w,
    uint8_t h,
    const char* text);
void widget_add_button_element(
    Widget* widget,
    GuiButtonType button_type,
    const char* text,
    ButtonCallback callback,
    void* context);
void widget_reset(Widget* widget);

void submenu_set_header(Submenu* submenu, const char* header);
void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* context);
void submenu_reset(Submenu* submenu);

void lfrfid_widget_callback(GuiButtonType result, InputType type, void* context);
void lfrfid_t5577_dump_format(const LfRfidT5577Dump* dump, FuriString* out);
bool lfrfid_t5577_dump_has_block0(const LfRfidT5577Dump* dump);
uint8_t lfrfid_t5577_dump_valid_block_count(const LfRfidT5577Dump* dump, uint8_t page);

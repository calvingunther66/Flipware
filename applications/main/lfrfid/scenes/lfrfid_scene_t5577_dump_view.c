#include "../lfrfid_i.h"

void lfrfid_scene_t5577_dump_view_on_enter(void* context) {
    LfRfid* app = context;
    Widget* widget = app->widget;

    FuriString* display_text = furi_string_alloc();
    lfrfid_t5577_dump_format(&app->t5577_dump, display_text);

    widget_add_text_scroll_element(widget, 0, 0, 128, 50, furi_string_get_cstr(display_text));
    if(scene_manager_has_previous_scene(app->scene_manager, LfRfidSceneExtraActions)) {
        widget_add_button_element(widget, GuiButtonTypeLeft, "Retry", lfrfid_widget_callback, app);
        widget_add_button_element(widget, GuiButtonTypeRight, "Save", lfrfid_widget_callback, app);
        notification_message_block(app->notifications, &sequence_set_green_255);
    } else {
        widget_add_button_element(
            widget, GuiButtonTypeRight, "Write", lfrfid_widget_callback, app);
    }

    furi_string_free(display_text);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewWidget);
}

bool lfrfid_scene_t5577_dump_view_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(scene_manager_has_previous_scene(app->scene_manager, LfRfidSceneExtraActions)) {
            if(event.event == GuiButtonTypeLeft) {
                scene_manager_next_scene(app->scene_manager, LfRfidSceneT5577Read);
                consumed = true;
            } else if(event.event == GuiButtonTypeRight) {
                scene_manager_next_scene(app->scene_manager, LfRfidSceneT5577SaveName);
                consumed = true;
            }
        } else if(event.event == GuiButtonTypeRight) {
            app->t5577_dump_is_write = true;
            scene_manager_next_scene(app->scene_manager, LfRfidSceneT5577DumpMode);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(scene_manager_search_and_switch_to_previous_scene(
               app->scene_manager, LfRfidSceneExtraActions)) {
            consumed = true;
        }
    }

    return consumed;
}

void lfrfid_scene_t5577_dump_view_on_exit(void* context) {
    LfRfid* app = context;
    notification_message_block(app->notifications, &sequence_reset_green);
    widget_reset(app->widget);
}

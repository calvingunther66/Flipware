#include "../lfrfid_i.h"

void lfrfid_scene_t5577_write_confirm_on_enter(void* context) {
    LfRfid* app = context;
    Widget* widget = app->widget;

    FuriString* text = furi_string_alloc();
    uint8_t p0_cnt = lfrfid_t5577_dump_valid_block_count(&app->t5577_dump, 0);
    uint8_t p1_cnt = lfrfid_t5577_dump_valid_block_count(&app->t5577_dump, 1);

    furi_string_printf(
        text,
        "\e#Write T5577 Dump\nFile: %s\nPage 0: %u/%u  Page 1: %u/%u\n",
        furi_string_get_cstr(app->file_name),
        p0_cnt,
        T5577_BLOCKS_IN_PAGE_0,
        p1_cnt,
        T5577_BLOCKS_IN_PAGE_1);

    if(lfrfid_t5577_dump_has_block0(&app->t5577_dump)) {
        furi_string_cat_printf(
            text,
            "WARNING: Block 0 config\n(%08lX) will be\noverwritten!\n",
            (unsigned long)app->t5577_dump.page[0].block[0]);
    }

    furi_string_cat(text, "Lock bits stay off.\nApply tag to Flipper's\nback, then press Write.");

    widget_add_text_scroll_element(widget, 0, 0, 128, 50, furi_string_get_cstr(text));
    widget_add_button_element(widget, GuiButtonTypeLeft, "Cancel", lfrfid_widget_callback, app);
    widget_add_button_element(widget, GuiButtonTypeRight, "Write", lfrfid_widget_callback, app);

    furi_string_free(text);
    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewWidget);
}

bool lfrfid_scene_t5577_write_confirm_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == GuiButtonTypeLeft) {
            if(!scene_manager_search_and_switch_to_previous_scene(
                   app->scene_manager, LfRfidSceneExtraActions)) {
                scene_manager_search_and_switch_to_previous_scene(
                    app->scene_manager, LfRfidSceneT5577DumpView);
            }
            consumed = true;
        } else if(event.event == GuiButtonTypeRight) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneT5577Write);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(!scene_manager_search_and_switch_to_previous_scene(
               app->scene_manager, LfRfidSceneExtraActions)) {
            scene_manager_search_and_switch_to_previous_scene(
                app->scene_manager, LfRfidSceneT5577DumpView);
        }
        consumed = true;
    }

    return consumed;
}

void lfrfid_scene_t5577_write_confirm_on_exit(void* context) {
    LfRfid* app = context;
    widget_reset(app->widget);
}

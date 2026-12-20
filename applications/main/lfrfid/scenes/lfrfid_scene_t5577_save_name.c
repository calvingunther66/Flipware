#include "../lfrfid_i.h"
#include <dolphin/dolphin.h>
#include <toolbox/name_generator.h>

void lfrfid_scene_t5577_save_name_on_enter(void* context) {
    LfRfid* app = context;
    TextInput* text_input = app->text_input;

    name_generator_make_auto(app->text_store, LFRFID_TEXT_STORE_SIZE, "T5577");

    text_input_set_header_text(text_input, "Name the T5577 dump");
    text_input_set_result_callback(
        text_input, lfrfid_text_input_callback, app, app->text_store, LFRFID_TEXT_STORE_SIZE, true);

    ValidatorIsFile* validator_is_file =
        validator_is_file_alloc_init(LFRFID_APP_FOLDER, LFRFID_APP_T5577_DUMP_EXTENSION, "");
    text_input_set_validator(text_input, validator_is_file_callback, validator_is_file);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewTextInput);
}

bool lfrfid_scene_t5577_save_name_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == LfRfidEventNext) {
            consumed = true;
            lfrfid_make_app_folder(app);

            furi_string_printf(
                app->file_path,
                "%s/%s%s",
                LFRFID_APP_FOLDER,
                app->text_store,
                LFRFID_APP_T5577_DUMP_EXTENSION);

            if(lfrfid_t5577_dump_save(&app->t5577_dump, furi_string_get_cstr(app->file_path))) {
                dolphin_deed(DolphinDeedRfidSave);

                Popup* popup = app->popup;
                popup_set_icon(popup, 36, 5, &I_DolphinSaved_92x58);
                popup_set_header(popup, "Saved", 15, 19, AlignLeft, AlignBottom);
                popup_set_context(popup, app);
                popup_set_callback(popup, lfrfid_popup_timeout_callback);
                popup_set_timeout(popup, 1500);
                popup_enable_timeout(popup);

                view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewPopup);
            } else {
                dialog_message_show_storage_error(app->dialogs, "Cannot save\ndump file");
                scene_manager_previous_scene(app->scene_manager);
            }
        } else if(event.event == LfRfidEventPopupClosed) {
            scene_manager_search_and_switch_to_previous_scene(
                app->scene_manager, LfRfidSceneExtraActions);
            consumed = true;
        }
    }

    return consumed;
}

void lfrfid_scene_t5577_save_name_on_exit(void* context) {
    LfRfid* app = context;
    TextInput* text_input = app->text_input;

    void* validator_context = text_input_get_validator_callback_context(text_input);
    text_input_set_validator(text_input, NULL, NULL);
    if(validator_context) {
        validator_is_file_free((ValidatorIsFile*)validator_context);
    }

    text_input_reset(text_input);
    popup_reset(app->popup);
}

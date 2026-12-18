#include "receiver_info.h"

#include <assets_icons.h>
#include <gui/elements.h>
#include <input/input.h>
#include <stdio.h>

struct SubGhzViewReceiverInfo {
    View* view;
    SubGhzViewReceiverInfoCallback callback;
    void* context;
};

typedef struct {
    FuriString* frequency_str;
    FuriString* modulation_str;
    FuriString* protocol_text;
    uint16_t history_idx;
    uint16_t history_total;
    bool can_send;
    bool can_save;
    bool has_gps;
    bool parse_error;
} SubGhzViewReceiverInfoModel;

void subghz_view_receiver_info_set_callback(
    SubGhzViewReceiverInfo* instance,
    SubGhzViewReceiverInfoCallback callback,
    void* context) {
    furi_assert(instance);
    instance->callback = callback;
    instance->context = context;
}

void subghz_view_receiver_info_set_data(
    SubGhzViewReceiverInfo* instance,
    const char* protocol_text,
    const char* frequency_str,
    const char* modulation_str,
    uint16_t history_idx,
    uint16_t history_total,
    bool can_send,
    bool can_save,
    bool has_gps) {
    furi_assert(instance);
    with_view_model(
        instance->view,
        SubGhzViewReceiverInfoModel * model,
        {
            furi_string_set(model->protocol_text, protocol_text ? protocol_text : "");
            furi_string_set(model->frequency_str, frequency_str ? frequency_str : "");
            furi_string_set(model->modulation_str, modulation_str ? modulation_str : "");
            model->history_idx = history_idx;
            model->history_total = history_total;
            model->can_send = can_send;
            model->can_save = can_save;
            model->has_gps = has_gps;
            model->parse_error = false;
        },
        true);
}

void subghz_view_receiver_info_set_error(
    SubGhzViewReceiverInfo* instance,
    uint16_t history_idx,
    uint16_t history_total) {
    furi_assert(instance);
    with_view_model(
        instance->view,
        SubGhzViewReceiverInfoModel * model,
        {
            furi_string_reset(model->protocol_text);
            furi_string_reset(model->frequency_str);
            furi_string_reset(model->modulation_str);
            model->history_idx = history_idx;
            model->history_total = history_total;
            model->can_send = false;
            model->can_save = false;
            model->has_gps = false;
            model->parse_error = true;
        },
        true);
}

void subghz_view_receiver_info_update_index(
    SubGhzViewReceiverInfo* instance,
    uint16_t history_idx,
    uint16_t history_total) {
    furi_assert(instance);
    with_view_model(
        instance->view,
        SubGhzViewReceiverInfoModel * model,
        {
            model->history_idx = history_idx;
            model->history_total = history_total;
        },
        true);
}

static void subghz_view_receiver_info_draw(Canvas* canvas, SubGhzViewReceiverInfoModel* model) {
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);

    if(model->parse_error) {
        canvas_draw_icon(canvas, 83, 22, &I_WarningDolphinFlip_45x42);
        canvas_draw_str_aligned(canvas, 13, 8, AlignLeft, AlignBottom, "Error history parse.");
    } else {
        if(furi_string_size(model->frequency_str)) {
            canvas_draw_str_aligned(
                canvas, 78, 0, AlignLeft, AlignTop, furi_string_get_cstr(model->frequency_str));
        }
        if(furi_string_size(model->modulation_str)) {
            canvas_draw_str_aligned(
                canvas, 113, 0, AlignLeft, AlignTop, furi_string_get_cstr(model->modulation_str));
        }
        if(furi_string_size(model->protocol_text)) {
            elements_multiline_text_aligned(
                canvas, 0, 0, AlignLeft, AlignTop, furi_string_get_cstr(model->protocol_text));
        }

        if(model->has_gps) {
            elements_button_left(canvas, "Geo");
        }
        if(model->can_send) {
            elements_button_center(canvas, "Send");
        }
        if(model->can_save) {
            elements_button_right(canvas, "Save");
        }
    }

    if(model->history_total > 0) {
        char idx_buf[16];
        snprintf(
            idx_buf,
            sizeof(idx_buf),
            "%u/%u",
            (unsigned)(model->history_idx + 1U),
            (unsigned)model->history_total);
        canvas_draw_str_aligned(canvas, 127, 10, AlignRight, AlignTop, idx_buf);
    }
}

static bool subghz_view_receiver_info_input(InputEvent* event, void* context) {
    furi_assert(context);
    SubGhzViewReceiverInfo* instance = context;

    if(event->key == InputKeyBack) {
        return false;
    }

    if(event->key == InputKeyUp &&
       (event->type == InputTypeShort || event->type == InputTypeRepeat)) {
        if(instance->callback) {
            instance->callback(SubGhzCustomEventSceneReceiverInfoPrev, instance->context);
        }
        return true;
    }

    if(event->key == InputKeyDown &&
       (event->type == InputTypeShort || event->type == InputTypeRepeat)) {
        if(instance->callback) {
            instance->callback(SubGhzCustomEventSceneReceiverInfoNext, instance->context);
        }
        return true;
    }

    bool can_send = false;
    bool can_save = false;
    bool has_gps = false;
    with_view_model(
        instance->view,
        SubGhzViewReceiverInfoModel * model,
        {
            can_send = model->can_send;
            can_save = model->can_save;
            has_gps = model->has_gps;
        },
        false);

    if(event->key == InputKeyOk && can_send) {
        if(event->type == InputTypePress) {
            if(instance->callback) {
                instance->callback(SubGhzCustomEventSceneReceiverInfoTxStart, instance->context);
            }
            return true;
        } else if(event->type == InputTypeRelease) {
            if(instance->callback) {
                instance->callback(SubGhzCustomEventSceneReceiverInfoTxStop, instance->context);
            }
            return true;
        }
    } else if(event->key == InputKeyRight && can_save && event->type == InputTypeShort) {
        if(instance->callback) {
            instance->callback(SubGhzCustomEventSceneReceiverInfoSave, instance->context);
        }
        return true;
    } else if(event->key == InputKeyLeft && has_gps && event->type == InputTypeShort) {
        if(instance->callback) {
            instance->callback(SubGhzCustomEventSceneReceiverInfoSats, instance->context);
        }
        return true;
    }

    return false;
}

SubGhzViewReceiverInfo* subghz_view_receiver_info_alloc(void) {
    SubGhzViewReceiverInfo* instance = malloc(sizeof(SubGhzViewReceiverInfo));
    instance->callback = NULL;
    instance->context = NULL;

    instance->view = view_alloc();
    view_allocate_model(instance->view, ViewModelTypeLocking, sizeof(SubGhzViewReceiverInfoModel));
    view_set_context(instance->view, instance);
    view_set_draw_callback(instance->view, (ViewDrawCallback)subghz_view_receiver_info_draw);
    view_set_input_callback(instance->view, subghz_view_receiver_info_input);

    with_view_model(
        instance->view,
        SubGhzViewReceiverInfoModel * model,
        {
            model->frequency_str = furi_string_alloc();
            model->modulation_str = furi_string_alloc();
            model->protocol_text = furi_string_alloc();
            model->history_idx = 0;
            model->history_total = 0;
            model->can_send = false;
            model->can_save = false;
            model->has_gps = false;
            model->parse_error = false;
        },
        false);

    return instance;
}

void subghz_view_receiver_info_free(SubGhzViewReceiverInfo* instance) {
    furi_assert(instance);

    with_view_model(
        instance->view,
        SubGhzViewReceiverInfoModel * model,
        {
            furi_string_free(model->frequency_str);
            furi_string_free(model->modulation_str);
            furi_string_free(model->protocol_text);
        },
        false);

    view_free(instance->view);
    free(instance);
}

View* subghz_view_receiver_info_get_view(SubGhzViewReceiverInfo* instance) {
    furi_assert(instance);
    return instance->view;
}

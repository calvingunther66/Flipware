#include "text_box.h"
#include <gui/canvas.h>
#include <gui/elements.h>
#include <furi.h>
#include <stdint.h>

#define TEXT_BOX_TEXT_WIDTH           (120)
#define TEXT_BOX_TEXT_HEIGHT          (56)
#define TEXT_BOX_MAX_LINES_PER_SCREEN (10)

#define TEXT_BOX_LINES_SCROLL_SPEED_MEDIUM     (3)
#define TEXT_BOX_LINES_SCROLL_SPEED_FAST       (5)
#define TEXT_BOX_LINES_SCROLL_SPEED_SATURATION (9)

#define TEXT_BOX_CHECKPOINT_COUNT      (64)
#define TEXT_BOX_CHECKPOINT_BASE_SHIFT (3) // stride = 1 << 3 = 8

#define TEXT_BOX_FNV1A_OFFSET_BASIS (2166136261U)
#define TEXT_BOX_FNV1A_PRIME        (16777619U)

struct TextBox {
    View* view;

    uint16_t button_held_for_ticks;
};

typedef struct {
    TextBoxFont font;
    TextBoxFocus focus;
    const char* text;

    int32_t scroll_pos;
    int32_t scroll_num;
    int32_t lines_on_screen;

    int32_t line_offset;
    int32_t text_offset;
    FuriString* text_on_screen;
    FuriString* text_line;

    int32_t checkpoints[TEXT_BOX_CHECKPOINT_COUNT];
    uint32_t cached_prefix_hash;
    int32_t cached_total_lines;
    int32_t cached_last_line_offset;
    int32_t cached_text_len;
    int32_t cached_lines_on_screen;
    uint16_t checkpoint_count;
    uint8_t checkpoint_shift;
    TextBoxFont cached_font;
    bool cache_valid;

    bool formatted;
} TextBoxModel;

static void text_box_process_down(TextBox* text_box, uint8_t lines) {
    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            if(model->scroll_pos + lines < model->scroll_num) {
                model->scroll_pos += lines;
            } else {
                if(model->scroll_num > 0) {
                    model->scroll_pos = model->scroll_num - 1;
                }
            }
        },
        true);
}

static void text_box_process_up(TextBox* text_box, uint8_t lines) {
    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            if(model->scroll_pos - lines > 0) {
                model->scroll_pos -= lines;
            } else {
                model->scroll_pos = 0;
            }
        },
        true);
}

static bool text_box_view_input_callback(InputEvent* event, void* context) {
    furi_assert(context);

    TextBox* text_box = context;
    bool consumed = false;

    if(event->type == InputTypeShort || event->type == InputTypeRepeat) {
        int32_t scroll_speed = 1;
        if(text_box->button_held_for_ticks > TEXT_BOX_LINES_SCROLL_SPEED_FAST) {
            if(text_box->button_held_for_ticks % 2) {
                scroll_speed = 0;
            } else {
                scroll_speed =
                    (text_box->button_held_for_ticks > TEXT_BOX_LINES_SCROLL_SPEED_SATURATION) ?
                        TEXT_BOX_LINES_SCROLL_SPEED_FAST :
                        TEXT_BOX_LINES_SCROLL_SPEED_MEDIUM;
            }
        }

        if(event->key == InputKeyDown) {
            text_box_process_down(text_box, scroll_speed);
            consumed = true;
        } else if(event->key == InputKeyUp) {
            text_box_process_up(text_box, scroll_speed);
            consumed = true;
        }

        text_box->button_held_for_ticks++;
    } else if(event->type == InputTypeRelease) {
        text_box->button_held_for_ticks = 0;
        consumed = true;
    }

    return consumed;
}

static bool text_box_end_of_text_reached(TextBoxModel* model) {
    return model->text[model->text_offset] == '\0';
}

static void text_box_invalidate_cache(TextBoxModel* model) {
    model->checkpoint_count = 0;
    model->checkpoint_shift = TEXT_BOX_CHECKPOINT_BASE_SHIFT;
    model->cached_total_lines = 0;
    model->cached_last_line_offset = 0;
    model->cached_text_len = 0;
    model->cached_lines_on_screen = 0;
    model->cached_prefix_hash = 0;
    model->cache_valid = false;
}

static void text_box_record_checkpoint(TextBoxModel* model, int32_t line_idx, int32_t offset) {
    uint32_t uline = (uint32_t)line_idx;
    if((uline & ((1U << model->checkpoint_shift) - 1U)) != 0U) {
        return;
    }

    uint32_t slot = uline >> model->checkpoint_shift;
    while(slot >= TEXT_BOX_CHECKPOINT_COUNT) {
        if(model->checkpoint_shift >= 30U) {
            return;
        }
        uint16_t compacted = 0;
        for(uint16_t i = 0; i < model->checkpoint_count; i += 2) {
            model->checkpoints[compacted++] = model->checkpoints[i];
        }
        model->checkpoint_count = compacted;
        model->checkpoint_shift++;
        if((uline & ((1U << model->checkpoint_shift) - 1U)) != 0U) {
            return;
        }
        slot = uline >> model->checkpoint_shift;
    }

    model->checkpoints[slot] = offset;
    if(slot + 1 > model->checkpoint_count) {
        model->checkpoint_count = (uint16_t)(slot + 1);
    }
}

static void text_box_seek_next_line(Canvas* canvas, TextBoxModel* model) {
    size_t line_width = 0;

    while(!text_box_end_of_text_reached(model)) {
        char symb = model->text[model->text_offset];
        if(symb == '\n') {
            model->text_offset++;
            break;
        } else {
            size_t glyph_width = canvas_glyph_width(canvas, symb);
            if(line_width + glyph_width > TEXT_BOX_TEXT_WIDTH) {
                break;
            }
            line_width += glyph_width;
            model->text_offset++;
        }
    }
}

static void text_box_seek_to_line(Canvas* canvas, TextBoxModel* model, int32_t target_line) {
    if(target_line <= 0) {
        model->text_offset = 0;
        return;
    }

    int32_t current_line = 0;
    model->text_offset = 0;

    if(model->checkpoint_count > 0) {
        int32_t slot = target_line >> model->checkpoint_shift;
        if(slot >= model->checkpoint_count) {
            slot = model->checkpoint_count - 1;
        }
        model->text_offset = model->checkpoints[slot];
        current_line = slot << model->checkpoint_shift;
    }

    while(current_line < target_line && !text_box_end_of_text_reached(model)) {
        text_box_seek_next_line(canvas, model);
        current_line++;
    }
}

static void text_box_move_line_offset(Canvas* canvas, TextBoxModel* model, int32_t line_offset) {
    if(line_offset == 0) {
        return;
    }

    int32_t stride = 1 << model->checkpoint_shift;
    if(line_offset > 0 && line_offset < stride) {
        for(int32_t i = 0; i < line_offset; i++) {
            text_box_seek_next_line(canvas, model);
        }
    } else {
        int32_t target_line = model->line_offset + line_offset;
        if(target_line < 0) {
            target_line = 0;
        }
        text_box_seek_to_line(canvas, model, target_line);
    }
}

static void text_box_update_screen_text(Canvas* canvas, TextBoxModel* model) {
    furi_string_reset(model->text_on_screen);
    furi_string_reset(model->text_line);

    int32_t start_text_offset = model->text_offset;

    for(int32_t i = 0; i < model->lines_on_screen; i++) {
        int32_t current_line_text_offset = model->text_offset;
        text_box_seek_next_line(canvas, model);
        int32_t next_line_text_offset = model->text_offset;
        furi_string_set_strn(
            model->text_line,
            &model->text[current_line_text_offset],
            next_line_text_offset - current_line_text_offset);
        size_t str_len = furi_string_size(model->text_line);
        if(str_len == 0 || furi_string_get_char(model->text_line, str_len - 1) != '\n') {
            furi_string_push_back(model->text_line, '\n');
        }
        furi_string_cat(model->text_on_screen, model->text_line);

        if(text_box_end_of_text_reached(model)) break;
    }

    model->text_offset = start_text_offset;
}

static void text_box_update_text_on_screen(Canvas* canvas, TextBoxModel* model) {
    int32_t line_offset = model->scroll_pos - model->line_offset;
    text_box_move_line_offset(canvas, model, line_offset);
    text_box_update_screen_text(canvas, model);
    model->line_offset = model->scroll_pos;
}

static bool text_box_can_append_layout(const TextBoxModel* model, int32_t lines_on_screen) {
    if(!model->cache_valid || model->cached_total_lines <= 0 || model->cached_text_len <= 0) {
        return false;
    }
    if(model->cached_font != model->font || model->cached_lines_on_screen != lines_on_screen) {
        return false;
    }

    uint32_t hash = TEXT_BOX_FNV1A_OFFSET_BASIS;
    for(int32_t i = 0; i < model->cached_text_len; i++) {
        uint8_t c = (uint8_t)model->text[i];
        if(c == '\0') {
            return false;
        }
        hash ^= c;
        hash *= TEXT_BOX_FNV1A_PRIME;
    }

    return hash == model->cached_prefix_hash;
}

static void text_box_prepare_model(Canvas* canvas, TextBoxModel* model) {
    int32_t lines_on_screen = TEXT_BOX_TEXT_HEIGHT / canvas_current_font_height(canvas);
    model->lines_on_screen = lines_on_screen;
    model->scroll_num = 0;
    model->scroll_pos = 0;
    model->line_offset = 0;

    int32_t total_lines = 0;
    int32_t last_line_offset = 0;
    int32_t hashed_len = 0;
    uint32_t prefix_hash = TEXT_BOX_FNV1A_OFFSET_BASIS;
    bool need_scan = true;

    if(text_box_can_append_layout(model, lines_on_screen)) {
        total_lines = model->cached_total_lines;
        last_line_offset = model->cached_last_line_offset;
        hashed_len = model->cached_text_len;
        prefix_hash = model->cached_prefix_hash;

        if(model->text[hashed_len] != '\0') {
            total_lines--;
            model->text_offset = last_line_offset;
        } else {
            model->text_offset = hashed_len;
            need_scan = false;
        }
    } else {
        text_box_invalidate_cache(model);
        model->text_offset = 0;
    }

    if(need_scan) {
        do {
            last_line_offset = model->text_offset;
            text_box_record_checkpoint(model, total_lines, model->text_offset);
            text_box_seek_next_line(canvas, model);
            total_lines++;
        } while(!text_box_end_of_text_reached(model));
    }

    int32_t new_text_len = model->text_offset;
    for(int32_t i = hashed_len; i < new_text_len; i++) {
        prefix_hash ^= (uint8_t)model->text[i];
        prefix_hash *= TEXT_BOX_FNV1A_PRIME;
    }

    model->cached_total_lines = total_lines;
    model->cached_last_line_offset = last_line_offset;
    model->cached_text_len = new_text_len;
    model->cached_prefix_hash = prefix_hash;
    model->cached_font = model->font;
    model->cached_lines_on_screen = lines_on_screen;
    model->cache_valid = true;

    int32_t lines_num = total_lines + 1;
    if(lines_num > model->lines_on_screen) {
        model->scroll_num = lines_num - model->lines_on_screen;
        model->scroll_pos = (model->focus == TextBoxFocusEnd) ? model->scroll_num - 1 : 0;
    }

    if(model->scroll_pos > 0) {
        text_box_seek_to_line(canvas, model, model->scroll_pos);
    } else {
        model->text_offset = 0;
    }

    text_box_update_screen_text(canvas, model);
    model->line_offset = model->scroll_pos;
}

static void text_box_view_draw_callback(Canvas* canvas, void* _model) {
    TextBoxModel* model = _model;

    if(!model->text) {
        return;
    }

    canvas_clear(canvas);
    if(model->font == TextBoxFontText) {
        canvas_set_font(canvas, FontSecondary);
    } else if(model->font == TextBoxFontHex) {
        canvas_set_font(canvas, FontKeyboard);
    }

    if(!model->formatted) {
        text_box_prepare_model(canvas, model);
        model->formatted = true;
    }

    elements_slightly_rounded_frame(canvas, 0, 0, 124, 64);
    elements_scrollbar(canvas, model->scroll_pos, model->scroll_num);

    if(model->line_offset != model->scroll_pos) {
        text_box_update_text_on_screen(canvas, model);
    }
    elements_multiline_text(canvas, 3, 11, furi_string_get_cstr(model->text_on_screen));
}

TextBox* text_box_alloc(void) {
    TextBox* text_box = malloc(sizeof(TextBox));
    text_box->view = view_alloc();
    view_set_context(text_box->view, text_box);
    view_allocate_model(text_box->view, ViewModelTypeLocking, sizeof(TextBoxModel));
    view_set_draw_callback(text_box->view, text_box_view_draw_callback);
    view_set_input_callback(text_box->view, text_box_view_input_callback);

    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            model->text = NULL;
            model->text_on_screen = furi_string_alloc();
            model->text_line = furi_string_alloc();
            model->formatted = false;
            model->font = TextBoxFontText;
            text_box_invalidate_cache(model);
        },
        true);

    return text_box;
}

void text_box_free(TextBox* text_box) {
    furi_check(text_box);

    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            furi_string_free(model->text_on_screen);
            furi_string_free(model->text_line);
        },
        true);
    view_free(text_box->view);
    free(text_box);
}

View* text_box_get_view(TextBox* text_box) {
    furi_check(text_box);
    return text_box->view;
}

void text_box_reset(TextBox* text_box) {
    furi_check(text_box);

    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            model->text = NULL;
            model->font = TextBoxFontText;
            model->focus = TextBoxFocusStart;
            furi_string_reset(model->text_line);
            furi_string_reset(model->text_on_screen);
            model->line_offset = 0;
            model->text_offset = 0;
            model->lines_on_screen = 0;
            model->scroll_num = 0;
            model->scroll_pos = 0;
            model->formatted = false;
            text_box_invalidate_cache(model);
        },
        true);
}

void text_box_set_text(TextBox* text_box, const char* text) {
    furi_check(text_box);
    furi_check(text);

    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            model->text = text;
            model->formatted = false;
        },
        true);
}

void text_box_set_font(TextBox* text_box, TextBoxFont font) {
    furi_check(text_box);

    with_view_model(
        text_box->view,
        TextBoxModel * model,
        {
            if(model->font != font) {
                model->font = font;
                model->formatted = false;
                text_box_invalidate_cache(model);
            }
        },
        true);
}

void text_box_set_focus(TextBox* text_box, TextBoxFocus focus) {
    furi_check(text_box);

    with_view_model(text_box->view, TextBoxModel * model, { model->focus = focus; }, true);
}

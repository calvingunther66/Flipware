#include <furi.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/widget.h>
#include <gui/view.h>
#include <gui/view_i.h>

#include "../test.h" // IWYU pragma: keep

typedef struct {
    uint32_t update_count;
    uint32_t button_callback_count;
} GuiRedrawTestState;

static void gui_redraw_test_update_callback(View* view, void* context) {
    UNUSED(view);
    GuiRedrawTestState* state = context;
    state->update_count++;
}

static void gui_redraw_test_button_callback(GuiButtonType result, InputType type, void* context) {
    UNUSED(result);
    UNUSED(type);
    GuiRedrawTestState* state = context;
    state->button_callback_count++;
}

MU_TEST(test_variable_item_list_get_does_not_commit_redraw) {
    GuiRedrawTestState state = {0};
    VariableItemList* list = variable_item_list_alloc();
    View* view = variable_item_list_get_view(list);

    view_set_update_callback(view, gui_redraw_test_update_callback);
    view_set_update_callback_context(view, &state);

    VariableItem* item0 = variable_item_list_add(list, "Item 0", 2, NULL, NULL);
    VariableItem* item1 = variable_item_list_add(list, "Item 1", 2, NULL, NULL);
    mu_assert_int_eq(2, (int)state.update_count);

    state.update_count = 0;

    // Read-only lookups must not queue GUI redraws.
    mu_assert(variable_item_list_get(list, 0) == item0, "index 0 mismatch");
    mu_assert(variable_item_list_get(list, 1) == item1, "index 1 mismatch");
    mu_assert(variable_item_list_get(list, 2) == NULL, "out-of-range index should be NULL");
    mu_assert_int_eq(0, (int)state.update_count);

    // Explicit model commit emits exactly one redraw.
    with_view_model(view, void* model, { UNUSED(model); }, true);
    mu_assert_int_eq(1, (int)state.update_count);

    variable_item_list_free(list);
}

MU_TEST(test_widget_input_redraw_gated_on_consumed) {
    GuiRedrawTestState state = {0};
    Widget* widget = widget_alloc();
    View* view = widget_get_view(widget);

    widget_add_string_element(widget, 64, 16, AlignCenter, AlignTop, FontPrimary, "Title");
    widget_add_button_element(
        widget, GuiButtonTypeRight, "Next", gui_redraw_test_button_callback, &state);

    view_set_update_callback(view, gui_redraw_test_update_callback);
    view_set_update_callback_context(view, &state);

    // Unconsumed input events must emit zero updates.
    InputEvent unhandled_press = {.key = InputKeyUp, .type = InputTypePress};
    mu_assert(!view_input(view, &unhandled_press), "Up press should not be consumed");
    mu_assert_int_eq(0, (int)state.update_count);
    mu_assert_int_eq(0, (int)state.button_callback_count);

    InputEvent unhandled_short = {.key = InputKeyLeft, .type = InputTypeShort};
    mu_assert(!view_input(view, &unhandled_short), "Left short should not be consumed");
    mu_assert_int_eq(0, (int)state.update_count);
    mu_assert_int_eq(0, (int)state.button_callback_count);

    // Consumed input event must emit exactly one update and invoke the callback.
    InputEvent handled_short = {.key = InputKeyRight, .type = InputTypeShort};
    mu_assert(view_input(view, &handled_short), "Right short should be consumed");
    mu_assert_int_eq(1, (int)state.update_count);
    mu_assert_int_eq(1, (int)state.button_callback_count);

    widget_free(widget);
}

MU_TEST_SUITE(gui_redraw) {
    MU_RUN_TEST(test_variable_item_list_get_does_not_commit_redraw);
    MU_RUN_TEST(test_widget_input_redraw_gated_on_consumed);
}

int run_minunit_test_gui_redraw(void) {
    MU_RUN_SUITE(gui_redraw);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_gui_redraw)

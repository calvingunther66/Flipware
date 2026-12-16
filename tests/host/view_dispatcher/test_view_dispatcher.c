// Host unit test for view_dispatcher_check_id in applications/services/gui/view_dispatcher.c.
#include <furi.h>
#include "view_dispatcher.c"

#include <assert.h>

// Minimal stubs for RTOS/GUI dependencies called by view_dispatcher.c.
struct FuriEventLoop {
    int unused;
};

struct FuriMessageQueue {
    int unused;
};

FuriEventLoop* furi_event_loop_alloc(void) {
    return malloc(sizeof(FuriEventLoop));
}

void furi_event_loop_free(FuriEventLoop* instance) {
    free(instance);
}

void furi_event_loop_run(FuriEventLoop* instance) {
    UNUSED(instance);
}

void furi_event_loop_stop(FuriEventLoop* instance) {
    UNUSED(instance);
}

void furi_event_loop_tick_set(
    FuriEventLoop* instance,
    uint32_t interval,
    FuriEventLoopTickCallback callback,
    void* context) {
    UNUSED(instance);
    UNUSED(interval);
    UNUSED(callback);
    UNUSED(context);
}

void furi_event_loop_subscribe_message_queue(
    FuriEventLoop* instance,
    FuriMessageQueue* queue,
    FuriEventLoopEvent event,
    FuriEventLoopEventCallback callback,
    void* context) {
    UNUSED(instance);
    UNUSED(queue);
    UNUSED(event);
    UNUSED(callback);
    UNUSED(context);
}

void furi_event_loop_unsubscribe(FuriEventLoop* instance, FuriEventLoopObject* object) {
    UNUSED(instance);
    UNUSED(object);
}

FuriMessageQueue* furi_message_queue_alloc(uint32_t msg_count, uint32_t msg_size) {
    UNUSED(msg_count);
    UNUSED(msg_size);
    return malloc(sizeof(FuriMessageQueue));
}

void furi_message_queue_free(FuriMessageQueue* instance) {
    free(instance);
}

FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout) {
    UNUSED(instance);
    UNUSED(msg_ptr);
    UNUSED(timeout);
    return FuriStatusOk;
}

FuriStatus furi_message_queue_get(FuriMessageQueue* instance, void* msg_ptr, uint32_t timeout) {
    UNUSED(instance);
    UNUSED(msg_ptr);
    UNUSED(timeout);
    return FuriStatusOk;
}

ViewPort* view_port_alloc(void) {
    return malloc(sizeof(ViewPort));
}

void view_port_free(ViewPort* view_port) {
    free(view_port);
}

void view_port_draw_callback_set(ViewPort* view_port, ViewPortDrawCallback cb, void* ctx) {
    UNUSED(view_port);
    UNUSED(cb);
    UNUSED(ctx);
}

void view_port_input_callback_set(ViewPort* view_port, ViewPortInputCallback cb, void* ctx) {
    UNUSED(view_port);
    UNUSED(cb);
    UNUSED(ctx);
}

void view_port_ascii_callback_set(ViewPort* view_port, ViewPortAsciiCallback cb, void* ctx) {
    UNUSED(view_port);
    UNUSED(cb);
    UNUSED(ctx);
}

void view_port_enabled_set(ViewPort* view_port, bool enabled) {
    view_port->is_enabled = enabled;
}

ViewPortOrientation view_port_get_orientation(const ViewPort* view_port) {
    return view_port->orientation;
}

void view_port_set_orientation(ViewPort* view_port, ViewPortOrientation orientation) {
    view_port->orientation = orientation;
}

void view_port_update(ViewPort* view_port) {
    UNUSED(view_port);
}

void view_set_update_callback(View* view, ViewUpdateCallback callback) {
    view->update_callback = callback;
}

void view_set_update_callback_context(View* view, void* context) {
    view->update_callback_context = context;
}

void view_draw(View* view, Canvas* canvas) {
    UNUSED(view);
    UNUSED(canvas);
}

bool view_input(View* view, InputEvent* event) {
    UNUSED(view);
    UNUSED(event);
    return false;
}

bool view_ascii(View* view, AsciiEvent* event) {
    UNUSED(view);
    UNUSED(event);
    return false;
}

bool view_custom(View* view, uint32_t event) {
    UNUSED(view);
    UNUSED(event);
    return false;
}

uint32_t view_previous(View* view) {
    UNUSED(view);
    return VIEW_IGNORE;
}

void view_enter(View* view) {
    UNUSED(view);
}

void view_exit(View* view) {
    UNUSED(view);
}

void gui_lock(Gui* gui) {
    UNUSED(gui);
}

void gui_unlock(Gui* gui) {
    UNUSED(gui);
}

void gui_add_view_port(Gui* gui, ViewPort* view_port, GuiLayer layer) {
    UNUSED(gui);
    UNUSED(view_port);
    UNUSED(layer);
}

void gui_remove_view_port(Gui* gui, ViewPort* view_port) {
    UNUSED(gui);
    UNUSED(view_port);
}

void gui_view_port_send_to_front(Gui* gui, ViewPort* view_port) {
    UNUSED(gui);
    UNUSED(view_port);
}

void gui_view_port_send_to_back(Gui* gui, ViewPort* view_port) {
    UNUSED(gui);
    UNUSED(view_port);
}

const char* input_get_key_name(InputKey key) {
    UNUSED(key);
    return "";
}

const char* input_get_type_name(InputType type) {
    UNUSED(type);
    return "";
}

static void test_check_id_lifecycle(void) {
    ViewDispatcher* vd = view_dispatcher_alloc();
    assert(vd != NULL);

    View view_a = {0};
    View view_b = {0};
    View view_c = {0};

    // Empty dispatcher has no registered IDs
    assert(!view_dispatcher_check_id(vd, 0));
    assert(!view_dispatcher_check_id(vd, 1));
    assert(!view_dispatcher_check_id(vd, 42));
    assert(!view_dispatcher_check_id(vd, VIEW_NONE));
    assert(!view_dispatcher_check_id(vd, VIEW_IGNORE));

    // Adding a view registers only that ID
    view_dispatcher_add_view(vd, 0, &view_a);
    assert(view_dispatcher_check_id(vd, 0));
    assert(!view_dispatcher_check_id(vd, 1));

    // Multiple views registered simultaneously (including high uint32_t ID)
    const uint32_t high_id = 0xFFFFFFFDu;
    view_dispatcher_add_view(vd, 42, &view_b);
    view_dispatcher_add_view(vd, high_id, &view_c);
    assert(view_dispatcher_check_id(vd, 0));
    assert(view_dispatcher_check_id(vd, 42));
    assert(view_dispatcher_check_id(vd, high_id));
    assert(!view_dispatcher_check_id(vd, 43));

    // Removing a view clears only that ID
    view_dispatcher_remove_view(vd, 42);
    assert(view_dispatcher_check_id(vd, 0));
    assert(!view_dispatcher_check_id(vd, 42));
    assert(view_dispatcher_check_id(vd, high_id));

    // Re-adding a previously removed ID registers it again
    view_dispatcher_add_view(vd, 42, &view_b);
    assert(view_dispatcher_check_id(vd, 42));

    // Clean up all views before freeing dispatcher
    view_dispatcher_remove_view(vd, 0);
    view_dispatcher_remove_view(vd, 42);
    view_dispatcher_remove_view(vd, high_id);
    assert(!view_dispatcher_check_id(vd, 0));
    assert(!view_dispatcher_check_id(vd, 42));
    assert(!view_dispatcher_check_id(vd, high_id));

    view_dispatcher_free(vd);
}

int main(void) {
    test_check_id_lifecycle();
    printf("view_dispatcher host tests passed\n");
    return 0;
}

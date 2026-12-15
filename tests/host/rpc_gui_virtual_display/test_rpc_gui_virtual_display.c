#include <furi.h>
#include <gui/gui_i.h>
#include <assets_icons.h>
#include <momentum/momentum.h>
#include <rgb_backlight.h>
#include <rpc/rpc_i.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_BUFFER_SIZE (1024U)

/* ---- Stubs & mock state ---- */

const pb_msgdesc_t PB_Main_msg = {0};
const Icon I_Exp_module_connected_12x8 = {.width = 12, .height = 8};
const Icon I_Rpc_active_7x8 = {.width = 7, .height = 8};
MomentumSettings momentum_settings = {0};

struct ViewPort {
    uint8_t width;
    ViewPortDrawCallback draw_cb;
    void* draw_ctx;
    ViewPortInputCallback input_cb;
    void* input_ctx;
    GuiLayer layer;
    bool added;
};

struct RpcSession {
    RpcOwner owner;

    PBMessageHandler start_vd_handler;
    void* start_vd_ctx;

    PBMessageHandler stop_vd_handler;
    void* stop_vd_ctx;

    PBMessageHandler frame_handler;
    void* frame_ctx;

    size_t reply_count;
    uint32_t last_reply_cmd_id;
    PB_CommandStatus last_reply_status;
};

static Canvas g_canvas = {.width = 128, .height = 64};
static Gui g_gui = {.canvas = &g_canvas};
static int g_input_events_dummy = 0;

static size_t g_vp_alloc_count = 0;
static size_t g_vp_free_count = 0;
static size_t g_vp_update_count = 0;
static ViewPort* g_fullscreen_vp = NULL;

static size_t g_draw_str_count = 0;
static size_t g_draw_xbm_count = 0;
static uint8_t g_last_xbm[FRAME_BUFFER_SIZE];

static void reset_gui_counters(void) {
    g_vp_update_count = 0;
    g_draw_str_count = 0;
    g_draw_xbm_count = 0;
    memset(g_last_xbm, 0, sizeof(g_last_xbm));
}

void pb_release(const pb_msgdesc_t* fields, void* dest_struct) {
    (void)fields;
    (void)dest_struct;
}

void* furi_record_open(const char* name) {
    if(strcmp(name, RECORD_GUI) == 0) return &g_gui;
    if(strcmp(name, RECORD_INPUT_EVENTS) == 0) return &g_input_events_dummy;
    if(strcmp(name, RECORD_ASCII_EVENTS) == 0) return &g_input_events_dummy;
    assert(0 && "unexpected record name");
    return NULL;
}

void furi_record_close(const char* name) {
    (void)name;
}

void furi_pubsub_publish(FuriPubSub* pubsub, void* message) {
    (void)pubsub;
    (void)message;
}

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    (void)name;
    (void)stack_size;
    (void)callback;
    (void)context;
    return NULL;
}

void furi_thread_start(FuriThread* thread) {
    (void)thread;
}

FuriThreadId furi_thread_get_id(FuriThread* thread) {
    return thread;
}

uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    (void)thread_id;
    return flags;
}

uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    (void)flags;
    (void)options;
    (void)timeout;
    return 0;
}

void furi_thread_join(FuriThread* thread) {
    (void)thread;
}

void furi_thread_free(FuriThread* thread) {
    (void)thread;
}

uint32_t furi_get_tick(void) {
    return 0;
}

void furi_delay_tick(uint32_t ticks) {
    (void)ticks;
}

RGBBacklightRainbowMode rgb_backlight_get_rainbow_mode(void) {
    return RGBBacklightRainbowModeOff;
}

void rgb_backlight_get_color(uint8_t index, RgbColor* color) {
    (void)index;
    memset(color, 0, sizeof(*color));
}

size_t canvas_get_buffer_size(const Canvas* canvas) {
    assert(canvas == &g_canvas);
    return (canvas->width * canvas->height) / 8U;
}

void canvas_set_font(Canvas* canvas, Font font) {
    (void)canvas;
    (void)font;
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    (void)str;
    g_draw_str_count++;
}

void canvas_draw_xbm(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t w,
    size_t h,
    const uint8_t* bitmap) {
    (void)canvas;
    (void)x;
    (void)y;
    assert(w == 128 && h == 64);
    assert(bitmap != NULL);
    memcpy(g_last_xbm, bitmap, FRAME_BUFFER_SIZE);
    g_draw_xbm_count++;
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)icon;
}

uint8_t icon_get_width(const Icon* icon) {
    return icon->width;
}

ViewPort* view_port_alloc(void) {
    g_vp_alloc_count++;
    return calloc(1, sizeof(ViewPort));
}

void view_port_free(ViewPort* view_port) {
    assert(view_port != NULL);
    assert(!view_port->added);
    g_vp_free_count++;
    free(view_port);
}

void view_port_set_width(ViewPort* view_port, uint8_t width) {
    view_port->width = width;
}

void view_port_draw_callback_set(ViewPort* view_port, ViewPortDrawCallback callback, void* context) {
    view_port->draw_cb = callback;
    view_port->draw_ctx = context;
}

void view_port_input_callback_set(
    ViewPort* view_port,
    ViewPortInputCallback callback,
    void* context) {
    view_port->input_cb = callback;
    view_port->input_ctx = context;
}

void view_port_update(ViewPort* view_port) {
    assert(view_port != NULL);
    g_vp_update_count++;
}

void gui_add_view_port(Gui* gui, ViewPort* view_port, GuiLayer layer) {
    assert(gui == &g_gui);
    assert(view_port != NULL);
    view_port->layer = layer;
    view_port->added = true;
    if(layer == GuiLayerFullscreen) {
        assert(g_fullscreen_vp == NULL);
        g_fullscreen_vp = view_port;
    }
}

void gui_remove_view_port(Gui* gui, ViewPort* view_port) {
    assert(gui == &g_gui);
    assert(view_port != NULL);
    assert(view_port->added);
    view_port->added = false;
    if(view_port == g_fullscreen_vp) {
        g_fullscreen_vp = NULL;
    }
}

size_t gui_get_framebuffer_size(Gui* gui) {
    return canvas_get_buffer_size(gui->canvas);
}

void gui_add_framebuffer_callback(Gui* gui, GuiFramebufferCallback callback, void* context) {
    (void)gui;
    (void)callback;
    (void)context;
}

void gui_remove_framebuffer_callback(Gui* gui, GuiFramebufferCallback callback, void* context) {
    (void)gui;
    (void)callback;
    (void)context;
}

RpcOwner rpc_session_get_owner(RpcSession* session) {
    return session->owner;
}

void rpc_send(RpcSession* session, PB_Main* main_message) {
    (void)session;
    (void)main_message;
}

void rpc_send_and_release(RpcSession* session, PB_Main* main_message) {
    session->reply_count++;
    session->last_reply_cmd_id = main_message->command_id;
    session->last_reply_status = main_message->command_status;
}

void rpc_send_and_release_empty(RpcSession* session, uint32_t command_id, PB_CommandStatus status) {
    session->reply_count++;
    session->last_reply_cmd_id = command_id;
    session->last_reply_status = status;
}

void rpc_add_handler(RpcSession* session, pb_size_t message_tag, RpcHandler* handler) {
    if(message_tag == PB_Main_gui_start_virtual_display_request_tag) {
        session->start_vd_handler = handler->message_handler;
        session->start_vd_ctx = handler->context;
    } else if(message_tag == PB_Main_gui_stop_virtual_display_request_tag) {
        session->stop_vd_handler = handler->message_handler;
        session->stop_vd_ctx = handler->context;
    } else if(message_tag == PB_Main_gui_screen_frame_tag) {
        session->frame_handler = handler->message_handler;
        session->frame_ctx = handler->context;
    }
}

/* ---- Test helpers ---- */

/* Allocate exact size so ASan places a redzone immediately after `size` bytes. */
static pb_bytes_array_t* make_bytes(size_t size, uint8_t fill) {
    pb_bytes_array_t* arr = calloc(1, PB_BYTES_ARRAY_T_ALLOCSIZE(size));
    assert(arr != NULL);
    arr->size = (pb_size_t)size;
    if(size > 0) {
        memset(arr->bytes, fill, size);
    }
    return arr;
}

static void render_fullscreen(void) {
    assert(g_fullscreen_vp != NULL);
    assert(g_fullscreen_vp->draw_cb != NULL);
    g_fullscreen_vp->draw_cb(&g_canvas, g_fullscreen_vp->draw_ctx);
}

static void assert_buffer_all(const uint8_t* buf, size_t len, uint8_t expected) {
    for(size_t i = 0; i < len; i++) {
        assert(buf[i] == expected);
    }
}

/* ---- Tests ---- */

static void test_start_virtual_display_invalid_first_frame(void) {
    RpcSession session = {.owner = RpcOwnerUsb};
    void* rpc_gui = rpc_system_gui_alloc(&session);
    assert(session.start_vd_handler != NULL);
    assert(session.stop_vd_handler != NULL);
    assert(session.frame_handler != NULL);

    reset_gui_counters();

    /* 1. NULL data pointer when has_first_frame = true */
    {
        PB_Main req = {0};
        req.command_id = 1;
        req.which_content = PB_Main_gui_start_virtual_display_request_tag;
        req.content.gui_start_virtual_display_request.has_first_frame = true;
        req.content.gui_start_virtual_display_request.first_frame.data = NULL;

        session.start_vd_handler(&req, session.start_vd_ctx);
        assert(session.reply_count == 1);
        assert(session.last_reply_cmd_id == 1);
        assert(session.last_reply_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(g_fullscreen_vp == NULL);
    }

    /* 2. Invalid byte lengths: 0, 1, 1023, 1025 */
    const size_t bad_sizes[] = {0, 1, FRAME_BUFFER_SIZE - 1, FRAME_BUFFER_SIZE + 1};
    for(size_t i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); i++) {
        pb_bytes_array_t* data = make_bytes(bad_sizes[i], 0x41);
        PB_Main req = {0};
        req.command_id = (uint32_t)(10 + i);
        req.which_content = PB_Main_gui_start_virtual_display_request_tag;
        req.content.gui_start_virtual_display_request.has_first_frame = true;
        req.content.gui_start_virtual_display_request.first_frame.data = data;

        size_t prev_replies = session.reply_count;
        session.start_vd_handler(&req, session.start_vd_ctx);
        assert(session.reply_count == prev_replies + 1);
        assert(session.last_reply_cmd_id == req.command_id);
        assert(session.last_reply_status == PB_CommandStatus_ERROR_INVALID_PARAMETERS);
        assert(g_fullscreen_vp == NULL);

        free(data);
    }

    /* 3. Subsequent valid 1024-byte StartVirtualDisplay must succeed cleanly */
    {
        pb_bytes_array_t* data = make_bytes(FRAME_BUFFER_SIZE, 0x5A);
        PB_Main req = {0};
        req.command_id = 20;
        req.which_content = PB_Main_gui_start_virtual_display_request_tag;
        req.content.gui_start_virtual_display_request.has_first_frame = true;
        req.content.gui_start_virtual_display_request.first_frame.data = data;

        size_t prev_replies = session.reply_count;
        session.start_vd_handler(&req, session.start_vd_ctx);
        assert(session.reply_count == prev_replies + 1);
        assert(session.last_reply_cmd_id == 20);
        assert(session.last_reply_status == PB_CommandStatus_OK);
        assert(g_fullscreen_vp != NULL);

        render_fullscreen();
        assert(g_draw_xbm_count == 1);
        assert(g_draw_str_count == 0);
        assert_buffer_all(g_last_xbm, FRAME_BUFFER_SIZE, 0x5A);

        free(data);
    }

    /* 4. StopVirtualDisplay cleans up */
    {
        PB_Main stop_req = {0};
        stop_req.command_id = 21;
        stop_req.which_content = PB_Main_gui_stop_virtual_display_request_tag;
        session.stop_vd_handler(&stop_req, session.stop_vd_ctx);
        assert(session.last_reply_status == PB_CommandStatus_OK);
        assert(g_fullscreen_vp == NULL);
    }

    rpc_system_gui_free(rpc_gui);
    assert(g_vp_alloc_count == g_vp_free_count);
    printf("PASS: test_start_virtual_display_invalid_first_frame\n");
}

static void test_virtual_display_frame_validation(void) {
    RpcSession session = {.owner = RpcOwnerBle};
    void* rpc_gui = rpc_system_gui_alloc(&session);
    reset_gui_counters();

    /* Start without first_frame (first_frame.data == NULL is valid here) */
    {
        PB_Main req = {0};
        req.command_id = 100;
        req.which_content = PB_Main_gui_start_virtual_display_request_tag;
        req.content.gui_start_virtual_display_request.has_first_frame = false;
        req.content.gui_start_virtual_display_request.first_frame.data = NULL;

        session.start_vd_handler(&req, session.start_vd_ctx);
        assert(session.reply_count == 1);
        assert(session.last_reply_status == PB_CommandStatus_OK);
        assert(g_fullscreen_vp != NULL);

        render_fullscreen();
        assert(g_draw_xbm_count == 0);
        assert(g_draw_str_count > 0);
    }

    /* Null screen frame -> ignored safely, no reply, no view_port_update */
    {
        PB_Main frame = {0};
        frame.which_content = PB_Main_gui_screen_frame_tag;
        frame.content.gui_screen_frame.data = NULL;

        session.frame_handler(&frame, session.frame_ctx);
        assert(session.reply_count == 1);
        assert(g_vp_update_count == 0);

        render_fullscreen();
        assert(g_draw_xbm_count == 0);
    }

    /* Short / oversized screen frames before any valid frame -> ignored safely */
    const size_t bad_sizes[] = {0, 1, FRAME_BUFFER_SIZE - 1, FRAME_BUFFER_SIZE + 1};
    for(size_t i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); i++) {
        pb_bytes_array_t* data = make_bytes(bad_sizes[i], 0xEE);
        PB_Main frame = {0};
        frame.which_content = PB_Main_gui_screen_frame_tag;
        frame.content.gui_screen_frame.data = data;

        session.frame_handler(&frame, session.frame_ctx);
        assert(session.reply_count == 1);
        assert(g_vp_update_count == 0);

        render_fullscreen();
        assert(g_draw_xbm_count == 0);

        free(data);
    }

    /* Valid 1024-byte screen frame -> updates buffer and calls view_port_update */
    {
        pb_bytes_array_t* data = make_bytes(FRAME_BUFFER_SIZE, 0xA5);
        PB_Main frame = {0};
        frame.which_content = PB_Main_gui_screen_frame_tag;
        frame.content.gui_screen_frame.data = data;

        session.frame_handler(&frame, session.frame_ctx);
        assert(session.reply_count == 1);
        assert(g_vp_update_count == 1);

        render_fullscreen();
        assert(g_draw_xbm_count == 1);
        assert_buffer_all(g_last_xbm, FRAME_BUFFER_SIZE, 0xA5);

        free(data);
    }

    /* Malformed frames AFTER a valid frame must leave existing framebuffer untouched */
    {
        PB_Main null_frame = {0};
        null_frame.which_content = PB_Main_gui_screen_frame_tag;
        null_frame.content.gui_screen_frame.data = NULL;
        session.frame_handler(&null_frame, session.frame_ctx);
        assert(session.reply_count == 1);
        assert(g_vp_update_count == 1);

        for(size_t i = 0; i < sizeof(bad_sizes) / sizeof(bad_sizes[0]); i++) {
            pb_bytes_array_t* data = make_bytes(bad_sizes[i], 0xFF);
            PB_Main frame = {0};
            frame.which_content = PB_Main_gui_screen_frame_tag;
            frame.content.gui_screen_frame.data = data;

            session.frame_handler(&frame, session.frame_ctx);
            assert(session.reply_count == 1);
            assert(g_vp_update_count == 1);
            free(data);
        }

        render_fullscreen();
        assert(g_draw_xbm_count == 2);
        assert_buffer_all(g_last_xbm, FRAME_BUFFER_SIZE, 0xA5);
    }

    /* Second valid 1024-byte frame replaces buffer cleanly */
    {
        pb_bytes_array_t* data = make_bytes(FRAME_BUFFER_SIZE, 0x3C);
        PB_Main frame = {0};
        frame.which_content = PB_Main_gui_screen_frame_tag;
        frame.content.gui_screen_frame.data = data;

        session.frame_handler(&frame, session.frame_ctx);
        assert(session.reply_count == 1);
        assert(g_vp_update_count == 2);

        render_fullscreen();
        assert(g_draw_xbm_count == 3);
        assert_buffer_all(g_last_xbm, FRAME_BUFFER_SIZE, 0x3C);

        free(data);
    }

    rpc_system_gui_free(rpc_gui);
    assert(g_fullscreen_vp == NULL);
    assert(g_vp_alloc_count == g_vp_free_count);
    printf("PASS: test_virtual_display_frame_validation\n");
}

static void test_frame_when_not_started(void) {
    RpcSession session = {.owner = RpcOwnerBle};
    void* rpc_gui = rpc_system_gui_alloc(&session);
    reset_gui_counters();

    PB_Main null_frame = {0};
    null_frame.which_content = PB_Main_gui_screen_frame_tag;
    null_frame.content.gui_screen_frame.data = NULL;
    session.frame_handler(&null_frame, session.frame_ctx);

    pb_bytes_array_t* data = make_bytes(FRAME_BUFFER_SIZE, 0x11);
    PB_Main valid_frame = {0};
    valid_frame.which_content = PB_Main_gui_screen_frame_tag;
    valid_frame.content.gui_screen_frame.data = data;
    session.frame_handler(&valid_frame, session.frame_ctx);

    assert(session.reply_count == 0);
    assert(g_vp_update_count == 0);
    assert(g_fullscreen_vp == NULL);

    free(data);
    rpc_system_gui_free(rpc_gui);
    assert(g_vp_alloc_count == g_vp_free_count);
    printf("PASS: test_frame_when_not_started\n");
}

int main(void) {
    test_start_virtual_display_invalid_first_frame();
    test_virtual_display_frame_validation();
    test_frame_when_not_started();
    printf("All rpc_gui_virtual_display tests passed!\n");
    return 0;
}

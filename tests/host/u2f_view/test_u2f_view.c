// Host regression test for applications/main/u2f/views/u2f_view.c:
// verifies that only physical hardware button presses (INPUT_SEQUENCE_SOURCE_HARDWARE)
// can approve U2F/FIDO2 User Presence prompts or enter/submit Device UV PINs, while
// software input events (RPC, `input send`, ASCII fallback) are rejected.

#include "u2f_view.c"

struct Canvas {
    int unused;
};

struct Icon {
    int unused;
};

struct View {
    void* model;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
};

const Icon I_Drive_112x35, I_Connect_me_62x31, I_Connected_62x31, I_Auth_62x31, I_Error_62x31;

void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(str);
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(icon);
}

void elements_button_left(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

void elements_button_center(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

void elements_button_right(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
    free(view->model);
    free(view);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_cb = callback;
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    view->model = calloc(1, size);
}

void* view_get_model(View* view) {
    return view->model;
}

void view_commit_model(View* view, bool update) {
    UNUSED(view);
    UNUSED(update);
}

typedef struct {
    unsigned ok_count;
    unsigned back_count;
    unsigned menu_count;
    unsigned uv_submit_count;
} ActionCounts;

static void reset_counts(ActionCounts* counts) {
    memset(counts, 0, sizeof(*counts));
}

static void action_cb(U2fViewAction action, void* context) {
    ActionCounts* counts = context;
    if(action == U2fViewActionOk) {
        counts->ok_count++;
    } else if(action == U2fViewActionBack) {
        counts->back_count++;
    } else if(action == U2fViewActionMenu) {
        counts->menu_count++;
    } else if(action == U2fViewActionUvSubmit) {
        counts->uv_submit_count++;
    }
}

static bool send_event(View* view, uint8_t source, InputKey key, InputType type) {
    InputEvent ev = {0};
    ev.sequence_source = source;
    ev.key = key;
    ev.type = type;
    return view->input_cb(&ev, view->context);
}

static void test_up_prompts_require_hardware_input(void) {
    const U2fViewMsg prompt_states[] = {
        U2fMsgFido2SignIn,
        U2fMsgFido2Create,
        U2fMsgFido2Reset,
        U2fMsgFido2Select,
        U2fMsgRegister,
        U2fMsgAuth,
    };

    ActionCounts counts;
    U2fView* u2f = u2f_view_alloc();
    u2f_view_set_action_callback(u2f, action_cb, &counts);
    View* view = u2f_view_get_view(u2f);

    for(size_t i = 0; i < sizeof(prompt_states) / sizeof(prompt_states[0]); i++) {
        U2fViewMsg state = prompt_states[i];
        u2f_view_set_state(u2f, state);

        // Software OK (short and long) must be consumed and rejected
        reset_counts(&counts);
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyOk, InputTypeShort));
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyOk, InputTypeLong));
        assert(counts.ok_count == 0);
        assert(counts.back_count == 0);
        assert(counts.menu_count == 0);
        assert(counts.uv_submit_count == 0);

        // Non-hardware source values (2, 3) must also be rejected
        assert(send_event(view, 2u, InputKeyOk, InputTypeShort));
        assert(send_event(view, 3u, InputKeyOk, InputTypeShort));
        assert(counts.ok_count == 0);

        // Software Back (short and long) must be consumed so ViewDispatcher
        // cannot navigate away from or dismiss an active prompt
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyBack, InputTypeShort));
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyBack, InputTypeLong));
        assert(counts.back_count == 0);

        // Software Right must not open menu during an active prompt
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyRight, InputTypeShort));
        assert(counts.menu_count == 0);

        // Hardware OK must approve the prompt
        reset_counts(&counts);
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyOk, InputTypeShort));
        assert(counts.ok_count == 1);

        // Hardware Back must deny FIDO2 prompts
        if(u2f_view_is_fido2_prompt(state)) {
            reset_counts(&counts);
            assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
            assert(counts.back_count == 1);
        }
    }

    u2f_view_free(u2f);
}

static void test_uv_pin_requires_hardware_input(void) {
    ActionCounts counts;
    U2fView* u2f = u2f_view_alloc();
    u2f_view_set_action_callback(u2f, action_cb, &counts);
    View* view = u2f_view_get_view(u2f);

    u2f_view_set_uv_prompt(u2f, "Enter Device PIN", "example.com", 5, false);

    // Software key presses must not populate uv_seq, submit, or cancel
    reset_counts(&counts);
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyUp, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyDown, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyLeft, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyRight, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyOk, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyOk, InputTypeLong));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyBack, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyBack, InputTypeLong));
    assert(counts.ok_count == 0);
    assert(counts.back_count == 0);
    assert(counts.uv_submit_count == 0);

    char seq[16] = {0};
    u2f_view_get_uv_seq(u2f, seq, sizeof(seq));
    assert(strcmp(seq, "") == 0);

    // Hardware key presses must enter PIN digits, ignore software interference, and submit
    reset_counts(&counts);
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyUp, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyDown, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyLeft, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyRight, InputTypeShort));

    // Software Back must not delete entered digits or cancel
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyBack, InputTypeShort));
    // Software OK long must not submit
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyOk, InputTypeLong));
    assert(counts.uv_submit_count == 0);
    assert(counts.back_count == 0);

    // Hardware Back deletes last digit, Hardware Ok appends 'O'
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyOk, InputTypeShort));
    assert(counts.back_count == 0);

    // Hardware OK long submits the 4-key PIN
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyOk, InputTypeLong));
    assert(counts.uv_submit_count == 1);

    u2f_view_get_uv_seq(u2f, seq, sizeof(seq));
    assert(strcmp(seq, "UDLO") == 0);

    // Hardware Back when empty cancels UV PIN entry
    reset_counts(&counts);
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
    assert(counts.back_count == 1);

    u2f_view_free(u2f);
}

static void test_idle_states_block_software_actions(void) {
    const U2fViewMsg idle_states[] = {
        U2fMsgNotConnected,
        U2fMsgIdle,
        U2fMsgLocked,
    };

    ActionCounts counts;
    U2fView* u2f = u2f_view_alloc();
    u2f_view_set_action_callback(u2f, action_cb, &counts);
    View* view = u2f_view_get_view(u2f);

    for(size_t i = 0; i < sizeof(idle_states) / sizeof(idle_states[0]); i++) {
        u2f_view_set_state(u2f, idle_states[i]);

        // Software input must not fire OK or Menu callbacks in idle states
        reset_counts(&counts);
        assert(!send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyOk, InputTypeShort));
        assert(!send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyRight, InputTypeShort));
        assert(!send_event(view, INPUT_SEQUENCE_SOURCE_SOFTWARE, InputKeyBack, InputTypeShort));
        assert(counts.ok_count == 0);
        assert(counts.menu_count == 0);
        assert(counts.back_count == 0);

        // Hardware Right opens menu as before
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyRight, InputTypeShort));
        assert(counts.menu_count == 1);

        // Hardware Back is not consumed so ViewDispatcher can exit the idle app
        assert(!send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
        assert(counts.back_count == 0);
    }

    u2f_view_free(u2f);
}

int main(void) {
    test_up_prompts_require_hardware_input();
    test_uv_pin_requires_hardware_input();
    test_idle_states_block_software_actions();
    puts("u2f_view: ok");
    return 0;
}

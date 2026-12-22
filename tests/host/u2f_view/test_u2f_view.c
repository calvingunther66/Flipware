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

struct FuriString {
    char buf[128];
};

struct View {
    void* model;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
};

const Icon I_Drive_112x35, I_Connect_me_62x31, I_Connected_62x31, I_Auth_62x31, I_Error_62x31,
    I_Pin_back_arrow_10x8;

typedef struct {
    int32_t x;
    int32_t y;
    const Icon* icon;
} RecordedIcon;

typedef struct {
    int32_t x;
    int32_t y;
    Align horizontal;
    Align vertical;
    char str[128];
} RecordedStr;

typedef struct {
    size_t icon_count;
    RecordedIcon icons[16];
    size_t str_count;
    RecordedStr strs[16];
    size_t button_left_count;
    size_t button_center_count;
    char last_button_center[32];
    size_t fit_width_count;
    size_t last_fit_width;
} DrawLog;

static DrawLog g_draw_log;

static void reset_draw_log(void) {
    memset(&g_draw_log, 0, sizeof(g_draw_log));
}

FuriString* furi_string_alloc_set_str(const char* str) {
    FuriString* s = calloc(1, sizeof(FuriString));
    assert(s != NULL);
    snprintf(s->buf, sizeof(s->buf), "%s", str ? str : "");
    return s;
}

const char* furi_string_get_cstr(const FuriString* str) {
    assert(str != NULL);
    return str->buf;
}

void furi_string_free(FuriString* str) {
    free(str);
}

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
    if(g_draw_log.str_count < sizeof(g_draw_log.strs) / sizeof(g_draw_log.strs[0])) {
        RecordedStr* rec = &g_draw_log.strs[g_draw_log.str_count++];
        rec->x = x;
        rec->y = y;
        rec->horizontal = horizontal;
        rec->vertical = vertical;
        snprintf(rec->str, sizeof(rec->str), "%s", str ? str : "");
    }
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    UNUSED(canvas);
    if(g_draw_log.icon_count < sizeof(g_draw_log.icons) / sizeof(g_draw_log.icons[0])) {
        RecordedIcon* rec = &g_draw_log.icons[g_draw_log.icon_count++];
        rec->x = x;
        rec->y = y;
        rec->icon = icon;
    }
}

void elements_button_left(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
    g_draw_log.button_left_count++;
}

void elements_button_center(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    g_draw_log.button_center_count++;
    snprintf(
        g_draw_log.last_button_center, sizeof(g_draw_log.last_button_center), "%s", str ? str : "");
}

void elements_button_right(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

void elements_string_fit_width(Canvas* canvas, FuriString* string, size_t width) {
    UNUSED(canvas);
    assert(string != NULL);
    g_draw_log.fit_width_count++;
    g_draw_log.last_fit_width = width;
    // Approximate 5px per character for FontSecondary host check
    const size_t char_px = 5U;
    size_t max_chars = width / char_px;
    size_t len = strlen(string->buf);
    if(len > max_chars && max_chars >= 3U) {
        string->buf[max_chars - 3U] = '.';
        string->buf[max_chars - 2U] = '.';
        string->buf[max_chars - 1U] = '.';
        string->buf[max_chars] = '\0';
    }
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

    u2f_view_set_uv_prompt(u2f, "Enter Device PIN", "example.com", 5, false, "Deny");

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

static bool has_recorded_icon(const Icon* icon, int32_t x, int32_t y) {
    for(size_t i = 0; i < g_draw_log.icon_count; i++) {
        if(g_draw_log.icons[i].icon == icon && g_draw_log.icons[i].x == x &&
           g_draw_log.icons[i].y == y) {
            return true;
        }
    }
    return false;
}

static const RecordedStr* find_recorded_str_at_y(int32_t y) {
    for(size_t i = 0; i < g_draw_log.str_count; i++) {
        if(g_draw_log.strs[i].y == y) {
            return &g_draw_log.strs[i];
        }
    }
    return NULL;
}

static bool ends_with(const char* str, const char* suffix) {
    size_t str_len = strlen(str);
    size_t suffix_len = strlen(suffix);
    return str_len >= suffix_len && strcmp(str + str_len - suffix_len, suffix) == 0;
}

static void test_fido2_prompts_draw_back_hint_and_fit_width(void) {
    const U2fViewMsg fido2_states[] = {
        U2fMsgFido2Create,
        U2fMsgFido2SignIn,
        U2fMsgFido2Reset,
        U2fMsgFido2Select,
    };
    const char* long_rp = "very-long-relying-party-subdomain.example.co.uk";
    const char* long_acct = "extremely.long.passkey.account.name@example.org";
    assert(strlen(long_rp) == 47U);
    assert(strlen(long_acct) == 47U);

    ActionCounts counts;
    Canvas canvas = {0};
    U2fView* u2f = u2f_view_alloc();
    u2f_view_set_action_callback(u2f, action_cb, &counts);
    View* view = u2f_view_get_view(u2f);
    u2f_view_set_prompt_info(u2f, long_rp, long_acct);

    for(size_t i = 0; i < sizeof(fido2_states) / sizeof(fido2_states[0]); i++) {
        u2f_view_set_state(u2f, fido2_states[i]);
        reset_draw_log();
        view->draw_cb(&canvas, view->model);

        assert(g_draw_log.button_left_count == 0);
        assert(g_draw_log.button_center_count == 1);
        assert(strcmp(g_draw_log.last_button_center, "OK") == 0);
        assert(has_recorded_icon(&I_Pin_back_arrow_10x8, 0, 54));

        const RecordedStr* back_label = find_recorded_str_at_y(61);
        assert(back_label != NULL);
        assert(back_label->x == 12);
        assert(back_label->horizontal == AlignLeft);
        assert(back_label->vertical == AlignBottom);
        assert(strcmp(back_label->str, "Deny") == 0);

        assert(g_draw_log.fit_width_count == 2);
        assert(g_draw_log.last_fit_width == 120U);

        const RecordedStr* line1 = find_recorded_str_at_y(20);
        const RecordedStr* line2 = find_recorded_str_at_y(33);
        assert(line1 != NULL && line2 != NULL);
        assert(line1->x == 64 && line1->horizontal == AlignCenter && line1->vertical == AlignTop);
        assert(line2->x == 64 && line2->horizontal == AlignCenter && line2->vertical == AlignTop);
        assert(ends_with(line1->str, "..."));
        assert(ends_with(line2->str, "..."));
        assert(strlen(line1->str) * 5U <= 120U);
        assert(strlen(line2->str) * 5U <= 120U);

        // InputKeyLeft must not trigger Back/Deny on FIDO2 approval prompts
        reset_counts(&counts);
        assert(!send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyLeft, InputTypeShort));
        assert(counts.back_count == 0);
        assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
        assert(counts.back_count == 1);
    }

    u2f_view_free(u2f);
}

static void test_uv_pin_draws_back_hint_and_fits_rp_id(void) {
    const char* long_rp = "very-long-relying-party-subdomain.example.co.uk";
    assert(strlen(long_rp) == 47U);

    ActionCounts counts;
    Canvas canvas = {0};
    U2fView* u2f = u2f_view_alloc();
    u2f_view_set_action_callback(u2f, action_cb, &counts);
    View* view = u2f_view_get_view(u2f);

    u2f_view_set_uv_prompt(u2f, "Enter Device PIN", long_rp, 5, false, "Deny");

    // Empty UV PIN: shows Back icon + "Deny", center "4-8 keys", fitted rp_id
    reset_draw_log();
    view->draw_cb(&canvas, view->model);
    assert(g_draw_log.button_left_count == 0);
    assert(g_draw_log.button_center_count == 1);
    assert(strcmp(g_draw_log.last_button_center, "4-8 keys") == 0);
    assert(has_recorded_icon(&I_Pin_back_arrow_10x8, 0, 54));
    const RecordedStr* back_label = find_recorded_str_at_y(61);
    assert(back_label != NULL && strcmp(back_label->str, "Deny") == 0);

    assert(g_draw_log.fit_width_count == 1);
    assert(g_draw_log.last_fit_width == 120U);
    const RecordedStr* rp_line = find_recorded_str_at_y(18);
    assert(rp_line != NULL);
    assert(
        rp_line->x == 64 && rp_line->horizontal == AlignCenter && rp_line->vertical == AlignTop);
    assert(ends_with(rp_line->str, "..."));
    assert(strlen(rp_line->str) * 5U <= 120U);

    // Pressing InputKeyLeft appends 'L' and switches Back hint to "Del"
    reset_counts(&counts);
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyLeft, InputTypeShort));
    assert(counts.back_count == 0);

    reset_draw_log();
    view->draw_cb(&canvas, view->model);
    assert(g_draw_log.button_left_count == 0);
    assert(has_recorded_icon(&I_Pin_back_arrow_10x8, 0, 54));
    back_label = find_recorded_str_at_y(61);
    assert(back_label != NULL && strcmp(back_label->str, "Del") == 0);

    // Pressing InputKeyBack deletes 'L' and returns Back hint to "Deny"
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
    assert(counts.back_count == 0);

    reset_draw_log();
    view->draw_cb(&canvas, view->model);
    back_label = find_recorded_str_at_y(61);
    assert(back_label != NULL && strcmp(back_label->str, "Deny") == 0);

    // Pressing InputKeyBack when empty emits U2fViewActionBack
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeShort));
    assert(counts.back_count == 1);

    u2f_view_free(u2f);
}

static void test_uv_pin_cancel_hint_and_long_back_cleanup(void) {
    ActionCounts counts;
    Canvas canvas = {0};
    U2fView* u2f = u2f_view_alloc();
    u2f_view_set_action_callback(u2f, action_cb, &counts);
    View* view = u2f_view_get_view(u2f);

    // Setup prompt passes "Cancel" as the empty-input Back hint
    u2f_view_set_uv_prompt(u2f, "New Device PIN", "4-8 keys, Hold OK", 5, false, "Cancel");

    reset_draw_log();
    view->draw_cb(&canvas, view->model);
    const RecordedStr* back_label = find_recorded_str_at_y(61);
    assert(back_label != NULL && strcmp(back_label->str, "Cancel") == 0);

    // Entering keys switches Back hint to "Del"
    reset_counts(&counts);
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyUp, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyDown, InputTypeShort));
    reset_draw_log();
    view->draw_cb(&canvas, view->model);
    back_label = find_recorded_str_at_y(61);
    assert(back_label != NULL && strcmp(back_label->str, "Del") == 0);

    // Long-press Back consumes event, clears uv_seq buffer, and emits U2fViewActionBack
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyBack, InputTypeLong));
    assert(counts.back_count == 1);

    char seq[16] = {0};
    u2f_view_get_uv_seq(u2f, seq, sizeof(seq));
    assert(strcmp(seq, "") == 0);

    // After long-press Back, Back hint returns to "Cancel"
    reset_draw_log();
    view->draw_cb(&canvas, view->model);
    back_label = find_recorded_str_at_y(61);
    assert(back_label != NULL && strcmp(back_label->str, "Cancel") == 0);

    // Explicit u2f_view_clear_uv_seq also zeroes entered digits
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyLeft, InputTypeShort));
    assert(send_event(view, INPUT_SEQUENCE_SOURCE_HARDWARE, InputKeyRight, InputTypeShort));
    u2f_view_clear_uv_seq(u2f);
    u2f_view_get_uv_seq(u2f, seq, sizeof(seq));
    assert(strcmp(seq, "") == 0);

    u2f_view_free(u2f);
}

int main(void) {
    test_up_prompts_require_hardware_input();
    test_uv_pin_requires_hardware_input();
    test_idle_states_block_software_actions();
    test_fido2_prompts_draw_back_hint_and_fit_width();
    test_uv_pin_draws_back_hint_and_fits_rp_id();
    test_uv_pin_cancel_hint_and_long_back_cleanup();
    puts("u2f_view: ok");
    return 0;
}

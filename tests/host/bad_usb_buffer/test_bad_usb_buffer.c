#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "applications/main/bad_usb/helpers/ducky_script.c"

/* Minimal ASCII keymap for host testing (maps printable ASCII 0x20..0x7E to non-zero keycodes) */
const uint16_t hid_asciimap[128] = {
    [' '] = HID_KEYBOARD_SPACEBAR,
    ['0'] = HID_KEYBOARD_0,
    ['1'] = HID_KEYBOARD_1,
    ['2'] = HID_KEYBOARD_2,
    ['3'] = HID_KEYBOARD_3,
    ['4'] = HID_KEYBOARD_4,
    ['5'] = HID_KEYBOARD_5,
    ['6'] = HID_KEYBOARD_6,
    ['7'] = HID_KEYBOARD_7,
    ['8'] = HID_KEYBOARD_8,
    ['9'] = HID_KEYBOARD_9,
    ['A'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_A,
    ['B'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_B,
    ['C'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_C,
    ['D'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_D,
    ['E'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_E,
    ['F'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_F,
    ['G'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_G,
    ['H'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_H,
    ['I'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_I,
    ['J'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_J,
    ['K'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_K,
    ['L'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_L,
    ['M'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_M,
    ['N'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_N,
    ['O'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_O,
    ['P'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_P,
    ['Q'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_Q,
    ['R'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_R,
    ['S'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_S,
    ['T'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_T,
    ['U'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_U,
    ['V'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_V,
    ['W'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_W,
    ['X'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_X,
    ['Y'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_Y,
    ['Z'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_Z,
    ['a'] = HID_KEYBOARD_A,
    ['b'] = HID_KEYBOARD_B,
    ['c'] = HID_KEYBOARD_C,
    ['d'] = HID_KEYBOARD_D,
    ['e'] = HID_KEYBOARD_E,
    ['f'] = HID_KEYBOARD_F,
    ['g'] = HID_KEYBOARD_G,
    ['h'] = HID_KEYBOARD_H,
    ['i'] = HID_KEYBOARD_I,
    ['j'] = HID_KEYBOARD_J,
    ['k'] = HID_KEYBOARD_K,
    ['l'] = HID_KEYBOARD_L,
    ['m'] = HID_KEYBOARD_M,
    ['n'] = HID_KEYBOARD_N,
    ['o'] = HID_KEYBOARD_O,
    ['p'] = HID_KEYBOARD_P,
    ['q'] = HID_KEYBOARD_Q,
    ['r'] = HID_KEYBOARD_R,
    ['s'] = HID_KEYBOARD_S,
    ['t'] = HID_KEYBOARD_T,
    ['u'] = HID_KEYBOARD_U,
    ['v'] = HID_KEYBOARD_V,
    ['w'] = HID_KEYBOARD_W,
    ['x'] = HID_KEYBOARD_X,
    ['y'] = HID_KEYBOARD_Y,
    ['z'] = HID_KEYBOARD_Z,
    [':'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_SEMICOLON,
    ['-'] = HID_KEYBOARD_MINUS,
    ['_'] = KEY_MOD_LEFT_SHIFT | HID_KEYBOARD_MINUS,
    ['.'] = HID_KEYBOARD_DOT,
};

/* Mock Storage File with Storage IPC counters */
struct File {
    const uint8_t* data;
    uint8_t* owned_data;
    size_t size;
    size_t pos;
    size_t read_calls;
    size_t eof_calls;
    size_t seek_calls;
    bool inject_error_after;
    size_t error_offset;
    bool in_error;
};

File* storage_file_alloc(Storage* storage) {
    (void)storage;
    return calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    if(file) {
        free(file->owned_data);
        free(file);
    }
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    (void)open_mode;

    const char* layouts_prefix = BAD_USB_APP_PATH_LAYOUT_FOLDER "/";
    size_t prefix_len = strlen(layouts_prefix);
    if(strncmp(path, layouts_prefix, prefix_len) == 0) {
        const char* rel = path + prefix_len;
        free(file->owned_data);
        file->owned_data = NULL;
        file->data = NULL;
        file->size = 0;
        file->pos = 0;

        /* Synthetic short layout file to test incomplete (<256 byte) read handling */
        if(strcmp(rel, "_test_short.kl") == 0) {
            file->owned_data = calloc(1, 100);
            assert(file->owned_data != NULL);
            file->data = file->owned_data;
            file->size = 100;
            return true;
        }

        char host_path[512];
        int n = snprintf(
            host_path,
            sizeof(host_path),
            FW_ROOT "/applications/main/bad_usb/resources/badusb/assets/layouts/%s",
            rel);
        if((n <= 0) || ((size_t)n >= sizeof(host_path))) {
            return false;
        }

        FILE* fp = fopen(host_path, "rb");
        if(!fp) {
            return false;
        }
        if(fseek(fp, 0, SEEK_END) != 0) {
            fclose(fp);
            return false;
        }
        long sz = ftell(fp);
        if((sz < 0) || (fseek(fp, 0, SEEK_SET) != 0)) {
            fclose(fp);
            return false;
        }
        file->owned_data = malloc((size_t)sz);
        assert(file->owned_data != NULL);
        size_t rd = fread(file->owned_data, 1, (size_t)sz, fp);
        fclose(fp);
        file->data = file->owned_data;
        file->size = rd;
        return true;
    }

    return true;
}

bool storage_file_close(File* file) {
    (void)file;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t to_read) {
    /* Each call <= 65535 bytes maps 1:1 to StorageCommandFileRead IPC */
    file->read_calls++;
    if(file->in_error) {
        return 0;
    }
    if(file->inject_error_after && file->pos >= file->error_offset) {
        file->in_error = true;
        return 0;
    }
    size_t avail = (file->pos < file->size) ? (file->size - file->pos) : 0;
    if(file->inject_error_after && file->pos + avail > file->error_offset) {
        size_t allowed = file->error_offset - file->pos;
        if(to_read > allowed) {
            to_read = allowed;
            file->in_error = true;
        }
    }
    size_t n = (to_read < avail) ? to_read : avail;
    if(n > 0) {
        memcpy(buff, file->data + file->pos, n);
        file->pos += n;
    }
    return n;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    file->seek_calls++;
    file->in_error = false;
    if(from_start) {
        file->pos = (offset <= file->size) ? offset : file->size;
    } else {
        size_t next = file->pos + offset;
        file->pos = (next <= file->size) ? next : file->size;
    }
    return true;
}

bool storage_file_eof(File* file) {
    /* Maps 1:1 to StorageCommandFileEof IPC */
    file->eof_calls++;
    if(file->in_error) {
        return false;
    }
    return file->pos >= file->size;
}

/* Mock HID recording every pressed key */
typedef struct {
    uint16_t* keys;
    size_t count;
    size_t cap;
    size_t release_all_calls;
} MockHid;

static MockHid g_hid;

static void mock_hid_reset(void) {
    g_hid.count = 0;
    g_hid.release_all_calls = 0;
}

static void mock_hid_record(uint16_t key) {
    if(g_hid.count == g_hid.cap) {
        size_t new_cap = g_hid.cap ? g_hid.cap * 2 : 1024;
        g_hid.keys = realloc(g_hid.keys, new_cap * sizeof(uint16_t));
        assert(g_hid.keys != NULL);
        g_hid.cap = new_cap;
    }
    g_hid.keys[g_hid.count++] = key;
}

static void mock_hid_adjust_config(BadUsbHidConfig* cfg) {
    (void)cfg;
}
static void* mock_hid_init(BadUsbHidConfig* cfg) {
    (void)cfg;
    return &g_hid;
}
static void mock_hid_deinit(void* inst) {
    (void)inst;
}
static void mock_hid_set_state_cb(void* inst, HidStateCallback cb, void* ctx) {
    (void)inst;
    (void)cb;
    (void)ctx;
}
static bool mock_hid_is_connected(void* inst) {
    (void)inst;
    return true;
}
static bool mock_hid_kb_press(void* inst, uint16_t btn) {
    (void)inst;
    mock_hid_record(btn);
    return true;
}
static bool mock_hid_kb_release(void* inst, uint16_t btn) {
    (void)inst;
    (void)btn;
    return true;
}
static bool mock_hid_mouse_press(void* inst, uint8_t btn) {
    (void)inst;
    (void)btn;
    return true;
}
static bool mock_hid_mouse_release(void* inst, uint8_t btn) {
    (void)inst;
    (void)btn;
    return true;
}
static bool mock_hid_mouse_scroll(void* inst, int8_t delta) {
    (void)inst;
    (void)delta;
    return true;
}
static bool mock_hid_mouse_move(void* inst, int8_t dx, int8_t dy) {
    (void)inst;
    (void)dx;
    (void)dy;
    return true;
}
static bool mock_hid_consumer_press(void* inst, uint16_t btn) {
    (void)inst;
    (void)btn;
    return true;
}
static bool mock_hid_consumer_release(void* inst, uint16_t btn) {
    (void)inst;
    (void)btn;
    return true;
}
static bool mock_hid_release_all(void* inst) {
    (void)inst;
    g_hid.release_all_calls++;
    return true;
}
static uint8_t mock_hid_get_led_state(void* inst) {
    (void)inst;
    return HID_KB_LED_NUM;
}

static const BadUsbHidApi g_mock_hid_api = {
    .adjust_config = mock_hid_adjust_config,
    .init = mock_hid_init,
    .deinit = mock_hid_deinit,
    .set_state_callback = mock_hid_set_state_cb,
    .is_connected = mock_hid_is_connected,
    .kb_press = mock_hid_kb_press,
    .kb_release = mock_hid_kb_release,
    .mouse_press = mock_hid_mouse_press,
    .mouse_release = mock_hid_mouse_release,
    .mouse_scroll = mock_hid_mouse_scroll,
    .mouse_move = mock_hid_mouse_move,
    .consumer_press = mock_hid_consumer_press,
    .consumer_release = mock_hid_consumer_release,
    .release_all = mock_hid_release_all,
    .get_led_state = mock_hid_get_led_state,
};

const BadUsbHidApi* bad_usb_hid_get_interface(BadUsbHidInterface interface) {
    (void)interface;
    return &g_mock_hid_api;
}

typedef struct {
    size_t preload_reads;
    size_t preload_eofs;
    size_t exec_reads;
    size_t exec_eofs;
    size_t line_nb;
    size_t line_cur;
    size_t commands_executed;
    size_t keys_pressed;
    size_t error_line;
    char error[64];
    bool hit_error;
} RunResult;

static RunResult run_script(
    const uint8_t* data,
    size_t size,
    bool load_id_cfg,
    BadUsbHidConfig* out_cfg,
    bool inject_err,
    size_t err_offset) {
    BadUsbScript* bad_usb = calloc(1, sizeof(BadUsbScript));
    assert(bad_usb != NULL);

    BadUsbHidInterface iface = BadUsbHidInterfaceUsb;
    BadUsbHidConfig cfg;
    memset(&cfg, 0, sizeof(cfg));

    bad_usb->interface = &iface;
    bad_usb->hid_cfg = &cfg;
    bad_usb->load_id_cfg = load_id_cfg;
    bad_usb->hid = &g_mock_hid_api;
    bad_usb->line = furi_string_alloc();
    bad_usb->line_prev = furi_string_alloc();
    bad_usb->string_print = furi_string_alloc();
    bad_usb_script_set_default_keyboard_layout(bad_usb);

    File file;
    memset(&file, 0, sizeof(file));
    file.data = data;
    file.size = size;

    mock_hid_reset();

    bool preloaded = ducky_script_preload(bad_usb, &file);
    assert(preloaded);

    RunResult res;
    memset(&res, 0, sizeof(res));
    res.preload_reads = file.read_calls;
    res.preload_eofs = file.eof_calls;
    res.line_nb = bad_usb->st.line_nb;

    /* Reset counters for execution phase */
    file.read_calls = 0;
    file.eof_calls = 0;
    file.inject_error_after = inject_err;
    file.error_offset = err_offset;
    file.in_error = false;

    bad_usb->buf_len = 0;
    bad_usb->buf_start = 0;
    bad_usb->file_end = false;
    bad_usb->st.line_cur = 0;

    while(1) {
        int32_t ret = ducky_script_execute_next(bad_usb, &file);
        if(ret == SCRIPT_STATE_END) {
            break;
        } else if(ret == SCRIPT_STATE_ERROR) {
            res.hit_error = true;
            break;
        }
        res.commands_executed++;
    }

    res.exec_reads = file.read_calls;
    res.exec_eofs = file.eof_calls;
    res.line_cur = bad_usb->st.line_cur;
    res.error_line = bad_usb->st.error_line;
    strncpy(res.error, bad_usb->st.error, sizeof(res.error) - 1);
    res.error[sizeof(res.error) - 1] = '\0';
    res.keys_pressed = g_hid.count;

    if(out_cfg) {
        *out_cfg = cfg;
    }

    furi_string_free(bad_usb->line);
    furi_string_free(bad_usb->line_prev);
    furi_string_free(bad_usb->string_print);
    free(bad_usb);
    return res;
}

static void test_empty_file(void) {
    RunResult r = run_script((const uint8_t*)"", 0, false, NULL, false, 0);
    assert(r.line_nb == 0);
    assert(r.line_cur == 0);
    assert(r.commands_executed == 0);
    assert(r.keys_pressed == 0);
    assert(!r.hit_error);
    assert(r.preload_reads == 1);
    assert(r.preload_eofs == 0);
    assert(r.exec_reads == 1);
    assert(r.exec_eofs == 1);
}

static void test_missing_trailing_newline(void) {
    const char* script = "STRING abc\nSTRING def";
    RunResult r = run_script((const uint8_t*)script, strlen(script), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.line_nb == 2);
    assert(r.line_cur == 2);
    assert(r.commands_executed == 2);
    assert(r.keys_pressed == 6);
    assert(g_hid.keys[0] == HID_KEYBOARD_A);
    assert(g_hid.keys[5] == HID_KEYBOARD_F);
    assert(r.preload_reads == 1);
    assert(r.preload_eofs == 0);
    assert(r.exec_reads == 1);
    assert(r.exec_eofs == 1);
}

static void test_exact_512_with_trailing_nl(void) {
    /* 32 lines of "STRING 01234567\n" (16 bytes each) = 512 bytes exact */
    char buf[512];
    for(size_t i = 0; i < 32; i++) {
        memcpy(buf + i * 16, "STRING 01234567\n", 16);
    }
    RunResult r = run_script((const uint8_t*)buf, sizeof(buf), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.line_nb == 32);
    assert(r.line_cur == 32);
    assert(r.commands_executed == 32);
    assert(r.keys_pressed == 32 * 8);
    assert(r.preload_reads == 2);
    assert(r.preload_eofs == 0);
    assert(r.exec_reads == 2);
    assert(r.exec_eofs == 1);
}

static void test_exact_512_without_trailing_nl(void) {
    /* 31 lines of 16 bytes ("STRING 01234567\n") + 1 line of 16 bytes ("STRING 012345678") = 512 bytes */
    char buf[512];
    for(size_t i = 0; i < 31; i++) {
        memcpy(buf + i * 16, "STRING 01234567\n", 16);
    }
    memcpy(buf + 31 * 16, "STRING 012345678", 16);
    RunResult r = run_script((const uint8_t*)buf, sizeof(buf), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.line_nb == 32);
    assert(r.line_cur == 32);
    assert(r.commands_executed == 32);
    assert(r.keys_pressed == 31 * 8 + 9);
    assert(g_hid.keys[r.keys_pressed - 1] == HID_KEYBOARD_8);
    assert(r.preload_reads == 2);
    assert(r.preload_eofs == 0);
    assert(r.exec_reads == 2);
    assert(r.exec_eofs == 1);
}

static void test_long_line_crossing_255_and_512(void) {
    /* Single line > 600 bytes to exercise loop index > 255 and multi-sector refill */
    char buf[620];
    memcpy(buf, "STRING ", 7);
    for(size_t i = 7; i < 619; i++) {
        buf[i] = 'a';
    }
    buf[619] = '\n';
    RunResult r = run_script((const uint8_t*)buf, sizeof(buf), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.line_nb == 1);
    assert(r.line_cur == 1);
    assert(r.commands_executed == 1);
    assert(r.keys_pressed == 612);
    for(size_t i = 0; i < r.keys_pressed; i++) {
        assert(g_hid.keys[i] == HID_KEYBOARD_A);
    }
}

static void test_mid_file_read_error(void) {
    /* 1024-byte script; inject read error after 600 bytes */
    char buf[1024];
    for(size_t i = 0; i < 64; i++) {
        memcpy(buf + i * 16, "STRING 01234567\n", 16);
    }
    RunResult r = run_script((const uint8_t*)buf, sizeof(buf), false, NULL, true, 600);
    assert(!r.hit_error);
    assert(r.line_nb == 64);
    /* Only complete lines before byte 600 (600 / 16 = 37 lines) should execute cleanly */
    assert(r.line_cur == 37);
    assert(r.commands_executed == 37);
    assert(r.keys_pressed == 37 * 8);
}

static void test_id_and_repeat(void) {
    const char* script = "ID 1234:5678 Acme:Keyboard\n"
                         "STRING hi\n"
                         "REPEAT 2\n";
    BadUsbHidConfig cfg;
    RunResult r = run_script((const uint8_t*)script, strlen(script), true, &cfg, false, 0);
    assert(!r.hit_error);
    assert(r.line_nb == 3);
    assert(cfg.usb.vid == 0x1234);
    assert(cfg.usb.pid == 0x5678);
    assert(strcmp(cfg.usb.manuf, "Acme") == 0);
    assert(strcmp(cfg.usb.product, "Keyboard") == 0);
    /* "hi" executed once + 2 repeats = 3 * 2 = 6 keys */
    assert(r.keys_pressed == 6);
    assert(g_hid.keys[0] == HID_KEYBOARD_H);
    assert(g_hid.keys[1] == HID_KEYBOARD_I);
    assert(g_hid.keys[4] == HID_KEYBOARD_H);
    assert(g_hid.keys[5] == HID_KEYBOARD_I);
}

static void test_16kb_scripts(void) {
    /* 16,384 bytes = 1024 lines of "STRING 01234567\n" (16 bytes each) */
    const size_t total_size = 16384;
    char* buf = malloc(total_size);
    assert(buf != NULL);
    for(size_t i = 0; i < total_size / 16; i++) {
        memcpy(buf + i * 16, "STRING 01234567\n", 16);
    }

    RunResult r1 = run_script((const uint8_t*)buf, total_size, false, NULL, false, 0);
    size_t total_ipc_nl = r1.preload_reads + r1.preload_eofs + r1.exec_reads + r1.exec_eofs;
    printf(
        "16KB (trailing \\n): FILE_BUFFER_LEN=%d lines=%zu keys=%zu "
        "preload(read=%zu eof=%zu) exec(read=%zu eof=%zu) total_ipc=%zu\n",
        FILE_BUFFER_LEN,
        r1.line_nb,
        r1.keys_pressed,
        r1.preload_reads,
        r1.preload_eofs,
        r1.exec_reads,
        r1.exec_eofs,
        total_ipc_nl);
    assert(!r1.hit_error);
    assert(r1.line_nb == 1024);
    assert(r1.line_cur == 1024);
    assert(r1.commands_executed == 1024);
    assert(r1.keys_pressed == 1024 * 8);
    assert(total_ipc_nl <= 67);
    assert(total_ipc_nl == 67);

    /* Same 16,384 bytes WITHOUT trailing newline */
    buf[total_size - 1] = '8';
    RunResult r2 = run_script((const uint8_t*)buf, total_size, false, NULL, false, 0);
    size_t total_ipc_no_nl = r2.preload_reads + r2.preload_eofs + r2.exec_reads + r2.exec_eofs;
    printf(
        "16KB (no trailing \\n): FILE_BUFFER_LEN=%d lines=%zu keys=%zu "
        "preload(read=%zu eof=%zu) exec(read=%zu eof=%zu) total_ipc=%zu\n",
        FILE_BUFFER_LEN,
        r2.line_nb,
        r2.keys_pressed,
        r2.preload_reads,
        r2.preload_eofs,
        r2.exec_reads,
        r2.exec_eofs,
        total_ipc_no_nl);
    assert(!r2.hit_error);
    assert(r2.line_nb == 1024);
    assert(r2.line_cur == 1024);
    assert(r2.commands_executed == 1024);
    assert(r2.keys_pressed == 1023 * 8 + 9);
    assert(g_hid.keys[r2.keys_pressed - 1] == HID_KEYBOARD_8);
    assert(total_ipc_no_nl <= 67);
    assert(total_ipc_no_nl == 67);

    free(buf);
}

static void test_ducky_lang_aliases_and_direct_names(void) {
    /* Lowercase and uppercase short aliases */
    const char* s_de = "DUCKY_LANG de\nSTRING zy\n";
    RunResult r = run_script((const uint8_t*)s_de, strlen(s_de), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_Y);
    assert(g_hid.keys[1] == HID_KEYBOARD_Z);

    const char* s_de_upper = "DUCKY_LANG DE\nSTRING zy\n";
    r = run_script((const uint8_t*)s_de_upper, strlen(s_de_upper), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_Y);
    assert(g_hid.keys[1] == HID_KEYBOARD_Z);

    const char* s_fr = "DUCKY_LANG FR\nSTRING aq\n";
    r = run_script((const uint8_t*)s_fr, strlen(s_fr), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_Q);
    assert(g_hid.keys[1] == HID_KEYBOARD_A);

    /* Direct layout stem and .kl filename (including uppercase .KL) */
    const char* s_fr_ch = "DUCKY_LANG fr-CH\nSTRING zy\n";
    r = run_script((const uint8_t*)s_fr_ch, strlen(s_fr_ch), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_Y);
    assert(g_hid.keys[1] == HID_KEYBOARD_Z);

    const char* s_fr_ch_kl = "DUCKY_LANG fr-CH.kl\nSTRING zy\n";
    r = run_script((const uint8_t*)s_fr_ch_kl, strlen(s_fr_ch_kl), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_Y);
    assert(g_hid.keys[1] == HID_KEYBOARD_Z);

    const char* s_colemak = "DUCKY_LANG colemak.kl\nSTRING y\n";
    r = run_script((const uint8_t*)s_colemak, strlen(s_colemak), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 1);
    assert(g_hid.keys[0] == HID_KEYBOARD_O);

    const char* s_jp = "DUCKY_LANG jp\nSTRING \\_|@\n";
    r = run_script((const uint8_t*)s_jp, strlen(s_jp), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 4);
    assert(g_hid.keys[0] == 0x0087); /* HID_KEYBOARD_INTERNATIONAL_1 (\) */
    assert(g_hid.keys[1] == (KEY_MOD_LEFT_SHIFT | 0x0087)); /* Shift + INTL_1 (_) */
    assert(g_hid.keys[2] == (KEY_MOD_LEFT_SHIFT | 0x0089)); /* Shift + INTL_3 (|) */
    assert(g_hid.keys[3] == 0x002f); /* HID_KEYBOARD_OPEN_BRACKET (@ on JIS layout) */

    const char* s_ja_jp = "DUCKY_LANG ja-JP\nSTRING \\|\n";
    r = run_script((const uint8_t*)s_ja_jp, strlen(s_ja_jp), false, NULL, false, 0);
    assert(!r.hit_error);
    assert(r.keys_pressed == 2);
    assert(g_hid.keys[0] == 0x0087);
    assert(g_hid.keys[1] == (KEY_MOD_LEFT_SHIFT | 0x0089));

    /* Verify every bundled alias in ducky_layout_aliases[] loads a real 256-byte .kl file */
    BadUsbScript* bad_usb = calloc(1, sizeof(BadUsbScript));
    assert(bad_usb != NULL);
    bad_usb_script_set_default_keyboard_layout(bad_usb);
    for(size_t i = 0; i < COUNT_OF(ducky_layout_aliases); i++) {
        bool ok = ducky_set_keyboard_layout(bad_usb, ducky_layout_aliases[i].alias);
        assert(ok);
    }
    free(bad_usb);
}

static void test_ducky_lang_errors_and_security(void) {
    const char* cases[] = {
        "DUCKY_LANG nonexistent\nSTRING abc\n",
        "DUCKY_LANG\nSTRING abc\n",
        "DUCKY_LANG   \nSTRING abc\n",
        "DUCKY_LANG ../en-US\nSTRING abc\n",
        "DUCKY_LANG ../../etc/passwd\nSTRING abc\n",
        "DUCKY_LANG /en-US\nSTRING abc\n",
        "DUCKY_LANG sub/de-DE\nSTRING abc\n",
        "DUCKY_LANG sub\\de-DE\nSTRING abc\n",
        "DUCKY_LANG .hidden\nSTRING abc\n",
        "DUCKY_LANG _test_short.kl\nSTRING abc\n",
    };

    for(size_t i = 0; i < COUNT_OF(cases); i++) {
        RunResult r =
            run_script((const uint8_t*)cases[i], strlen(cases[i]), false, NULL, false, 0);
        assert(r.hit_error);
        assert(r.error_line == 1);
        assert(r.keys_pressed == 0);
        assert(strstr(r.error, "Invalid layout") != NULL);
        assert(strlen(r.error) < sizeof(r.error));
    }

    /* Error on line 2 after a valid line 1 */
    const char* line2_err = "REM header\nDUCKY_LANG missing_layout\nSTRING abc\n";
    RunResult r = run_script((const uint8_t*)line2_err, strlen(line2_err), false, NULL, false, 0);
    assert(r.hit_error);
    assert(r.error_line == 2);
    assert(r.keys_pressed == 0);
    assert(strcmp(r.error, "Invalid layout missing_layout") == 0);
}

static void run_script_on_existing_instance(
    BadUsbScript* bad_usb,
    const char* script,
    bool* out_hit_error,
    size_t* out_error_line) {
    File file;
    memset(&file, 0, sizeof(file));
    file.data = (const uint8_t*)script;
    file.size = strlen(script);

    mock_hid_reset();
    bad_usb->st.line_nb = 0;
    bad_usb->st.line_cur = 0;
    bad_usb->st.error_line = 0;
    bad_usb->st.error[0] = '\0';
    bad_usb->buf_len = 0;
    bad_usb->buf_start = 0;
    bad_usb->file_end = false;
    bad_usb->repeat_cnt = 0;

    assert(ducky_script_preload(bad_usb, &file));

    bool hit_error = false;
    while(1) {
        int32_t ret = ducky_script_execute_next(bad_usb, &file);
        if(ret == SCRIPT_STATE_END) {
            break;
        } else if(ret == SCRIPT_STATE_ERROR) {
            hit_error = true;
            break;
        }
    }
    if(out_hit_error) *out_hit_error = hit_error;
    if(out_error_line) *out_error_line = bad_usb->st.error_line;
}

static void test_ducky_lang_restore_and_idle_guard(void) {
    BadUsbScript* bad_usb = calloc(1, sizeof(BadUsbScript));
    assert(bad_usb != NULL);

    BadUsbHidInterface iface = BadUsbHidInterfaceUsb;
    BadUsbHidConfig cfg;
    memset(&cfg, 0, sizeof(cfg));

    bad_usb->interface = &iface;
    bad_usb->hid_cfg = &cfg;
    bad_usb->load_id_cfg = false;
    bad_usb->hid = &g_mock_hid_api;
    bad_usb->line = furi_string_alloc();
    bad_usb->line_prev = furi_string_alloc();
    bad_usb->string_print = furi_string_alloc();
    bad_usb_script_set_default_keyboard_layout(bad_usb);

    /* Configure user's default layout as fr-FR.kl */
    FuriString* fr_path = furi_string_alloc_set(BAD_USB_APP_PATH_LAYOUT_FOLDER "/fr-FR.kl");
    bad_usb_script_set_keyboard_layout(bad_usb, fr_path);
    furi_string_free(fr_path);
    assert(bad_usb->layout['a'] == HID_KEYBOARD_Q);
    assert(bad_usb->layout_default['a'] == HID_KEYBOARD_Q);

    /* Guard: bad_usb_script_set_keyboard_layout() must be a no-op while running */
    bad_usb->st.state = BadUsbStateRunning;
    FuriString* de_path = furi_string_alloc_set(BAD_USB_APP_PATH_LAYOUT_FOLDER "/de-DE.kl");
    bad_usb_script_set_keyboard_layout(bad_usb, de_path);
    furi_string_free(de_path);
    assert(bad_usb->layout['a'] == HID_KEYBOARD_Q);
    assert(bad_usb->layout_default['a'] == HID_KEYBOARD_Q);
    bad_usb->st.state = BadUsbStateIdle;

    /* Run 1: DUCKY_LANG de overrides layout during execution, then restores fr-FR on completion */
    bool hit_error = false;
    size_t error_line = 0;
    run_script_on_existing_instance(
        bad_usb, "DUCKY_LANG de\nSTRING az\n", &hit_error, &error_line);
    assert(!hit_error);
    assert(g_hid.count == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_A);
    assert(g_hid.keys[1] == HID_KEYBOARD_Y);
    assert(memcmp(bad_usb->layout, bad_usb->layout_default, sizeof(bad_usb->layout)) == 0);

    /* Run 2: script without DUCKY_LANG uses user's restored fr-FR layout */
    run_script_on_existing_instance(bad_usb, "STRING az\n", &hit_error, &error_line);
    assert(!hit_error);
    assert(g_hid.count == 2);
    assert(g_hid.keys[0] == HID_KEYBOARD_Q);
    assert(g_hid.keys[1] == HID_KEYBOARD_W);

    /* Run 3: error after DUCKY_LANG de must also restore fr-FR layout */
    run_script_on_existing_instance(
        bad_usb, "DUCKY_LANG de\nDUCKY_LANG nonexistent\nSTRING a\n", &hit_error, &error_line);
    assert(hit_error);
    assert(error_line == 2);
    assert(g_hid.count == 0);
    assert(memcmp(bad_usb->layout, bad_usb->layout_default, sizeof(bad_usb->layout)) == 0);

    /* Run 4: verify fr-FR still active */
    run_script_on_existing_instance(bad_usb, "STRING a\n", &hit_error, &error_line);
    assert(!hit_error);
    assert(g_hid.count == 1);
    assert(g_hid.keys[0] == HID_KEYBOARD_Q);

    furi_string_free(bad_usb->line);
    furi_string_free(bad_usb->line_prev);
    furi_string_free(bad_usb->string_print);
    free(bad_usb);
}

int main(void) {
    test_empty_file();
    test_missing_trailing_newline();
    test_exact_512_with_trailing_nl();
    test_exact_512_without_trailing_nl();
    test_long_line_crossing_255_and_512();
    test_mid_file_read_error();
    test_id_and_repeat();
    test_16kb_scripts();
    test_ducky_lang_aliases_and_direct_names();
    test_ducky_lang_errors_and_security();
    test_ducky_lang_restore_and_idle_guard();
    free(g_hid.keys);
    printf("bad_usb_buffer: all tests passed\n");
    return 0;
}

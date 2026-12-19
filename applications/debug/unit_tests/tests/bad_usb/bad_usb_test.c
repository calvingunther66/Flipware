#include "../test.h" // IWYU pragma: keep
#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>

#define BAD_USB_TEST_PATH(name) EXT_PATH(".tmp/unit_tests/bad_usb_" name ".txt")

static size_t bad_usb_test_read_calls = 0;
static size_t bad_usb_test_eof_calls = 0;

static size_t bad_usb_test_storage_file_read(File* file, void* buff, size_t to_read) {
    bad_usb_test_read_calls++;
    return storage_file_read(file, buff, to_read);
}

static bool bad_usb_test_storage_file_eof(File* file) {
    bad_usb_test_eof_calls++;
    return storage_file_eof(file);
}

#define storage_file_read bad_usb_test_storage_file_read
#define storage_file_eof  bad_usb_test_storage_file_eof
#include "../../../../main/bad_usb/helpers/ducky_script.c"
#undef storage_file_read
#undef storage_file_eof

#include "../../../../main/bad_usb/helpers/ducky_script_commands.c"
#include "../../../../main/bad_usb/helpers/ducky_script_keycodes.c"

typedef struct {
    size_t keys_pressed;
    uint16_t first_key;
    uint16_t last_key;
} BadUsbTestHid;

static BadUsbTestHid bad_usb_test_hid;

static void bad_usb_test_hid_adjust_config(BadUsbHidConfig* cfg) {
    UNUSED(cfg);
}
static void* bad_usb_test_hid_init(BadUsbHidConfig* cfg) {
    UNUSED(cfg);
    return &bad_usb_test_hid;
}
static void bad_usb_test_hid_deinit(void* inst) {
    UNUSED(inst);
}
static void bad_usb_test_hid_set_state_cb(void* inst, HidStateCallback cb, void* ctx) {
    UNUSED(inst);
    UNUSED(cb);
    UNUSED(ctx);
}
static bool bad_usb_test_hid_is_connected(void* inst) {
    UNUSED(inst);
    return true;
}
static bool bad_usb_test_hid_kb_press(void* inst, uint16_t btn) {
    BadUsbTestHid* hid = inst;
    if(hid->keys_pressed == 0) {
        hid->first_key = btn;
    }
    hid->last_key = btn;
    hid->keys_pressed++;
    return true;
}
static bool bad_usb_test_hid_kb_release(void* inst, uint16_t btn) {
    UNUSED(inst);
    UNUSED(btn);
    return true;
}
static bool bad_usb_test_hid_mouse_press(void* inst, uint8_t btn) {
    UNUSED(inst);
    UNUSED(btn);
    return true;
}
static bool bad_usb_test_hid_mouse_release(void* inst, uint8_t btn) {
    UNUSED(inst);
    UNUSED(btn);
    return true;
}
static bool bad_usb_test_hid_mouse_scroll(void* inst, int8_t delta) {
    UNUSED(inst);
    UNUSED(delta);
    return true;
}
static bool bad_usb_test_hid_mouse_move(void* inst, int8_t dx, int8_t dy) {
    UNUSED(inst);
    UNUSED(dx);
    UNUSED(dy);
    return true;
}
static bool bad_usb_test_hid_consumer_press(void* inst, uint16_t btn) {
    UNUSED(inst);
    UNUSED(btn);
    return true;
}
static bool bad_usb_test_hid_consumer_release(void* inst, uint16_t btn) {
    UNUSED(inst);
    UNUSED(btn);
    return true;
}
static bool bad_usb_test_hid_release_all(void* inst) {
    UNUSED(inst);
    return true;
}
static uint8_t bad_usb_test_hid_get_led_state(void* inst) {
    UNUSED(inst);
    return HID_KB_LED_NUM;
}

static const BadUsbHidApi bad_usb_test_hid_api = {
    .adjust_config = bad_usb_test_hid_adjust_config,
    .init = bad_usb_test_hid_init,
    .deinit = bad_usb_test_hid_deinit,
    .set_state_callback = bad_usb_test_hid_set_state_cb,
    .is_connected = bad_usb_test_hid_is_connected,
    .kb_press = bad_usb_test_hid_kb_press,
    .kb_release = bad_usb_test_hid_kb_release,
    .mouse_press = bad_usb_test_hid_mouse_press,
    .mouse_release = bad_usb_test_hid_mouse_release,
    .mouse_scroll = bad_usb_test_hid_mouse_scroll,
    .mouse_move = bad_usb_test_hid_mouse_move,
    .consumer_press = bad_usb_test_hid_consumer_press,
    .consumer_release = bad_usb_test_hid_consumer_release,
    .release_all = bad_usb_test_hid_release_all,
    .get_led_state = bad_usb_test_hid_get_led_state,
};

const BadUsbHidApi* bad_usb_hid_get_interface(BadUsbHidInterface interface) {
    UNUSED(interface);
    return &bad_usb_test_hid_api;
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
    uint16_t first_key;
    uint16_t last_key;
    uint32_t preload_ticks;
    size_t error_line;
    char error[64];
    bool hit_error;
} BadUsbRunResult;

static bool bad_usb_test_write_file(const char* path, const void* data, size_t size) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool ok = false;

    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        ok = (size == 0) || (storage_file_write(file, data, size) == size);
        storage_file_close(file);
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static bool bad_usb_test_run_file(const char* path, BadUsbRunResult* out) {
    memset(out, 0, sizeof(*out));
    memset(&bad_usb_test_hid, 0, sizeof(bad_usb_test_hid));

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    BadUsbScript* bad_usb = malloc(sizeof(BadUsbScript));
    memset(bad_usb, 0, sizeof(BadUsbScript));

    BadUsbHidInterface iface = BadUsbHidInterfaceUsb;
    BadUsbHidConfig cfg;
    memset(&cfg, 0, sizeof(cfg));

    bad_usb->interface = &iface;
    bad_usb->hid_cfg = &cfg;
    bad_usb->load_id_cfg = false;
    bad_usb->hid = &bad_usb_test_hid_api;
    bad_usb->line = furi_string_alloc();
    bad_usb->line_prev = furi_string_alloc();
    bad_usb->string_print = furi_string_alloc();
    bad_usb_script_set_default_keyboard_layout(bad_usb);

    bool opened = storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING);
    if(opened) {
        bad_usb_test_read_calls = 0;
        bad_usb_test_eof_calls = 0;
        uint32_t t0 = furi_get_tick();
        bool preloaded = ducky_script_preload(bad_usb, file);
        out->preload_ticks = furi_get_tick() - t0;
        out->preload_reads = bad_usb_test_read_calls;
        out->preload_eofs = bad_usb_test_eof_calls;
        out->line_nb = bad_usb->st.line_nb;

        if(preloaded) {
            bad_usb_test_read_calls = 0;
            bad_usb_test_eof_calls = 0;
            bad_usb->buf_len = 0;
            bad_usb->buf_start = 0;
            bad_usb->file_end = false;
            bad_usb->st.line_cur = 0;

            while(true) {
                int32_t ret = ducky_script_execute_next(bad_usb, file);
                if(ret == SCRIPT_STATE_END) {
                    break;
                } else if(ret == SCRIPT_STATE_ERROR) {
                    out->hit_error = true;
                    break;
                }
                out->commands_executed++;
            }

            out->exec_reads = bad_usb_test_read_calls;
            out->exec_eofs = bad_usb_test_eof_calls;
            out->line_cur = bad_usb->st.line_cur;
            out->error_line = bad_usb->st.error_line;
            strlcpy(out->error, bad_usb->st.error, sizeof(out->error));
            out->keys_pressed = bad_usb_test_hid.keys_pressed;
            out->first_key = bad_usb_test_hid.first_key;
            out->last_key = bad_usb_test_hid.last_key;
        }
        storage_file_close(file);
    }

    furi_string_free(bad_usb->line);
    furi_string_free(bad_usb->line_prev);
    furi_string_free(bad_usb->string_print);
    free(bad_usb);
    storage_file_free(file);
    storage_simply_remove(storage, path);
    furi_record_close(RECORD_STORAGE);
    return opened;
}

static bool bad_usb_test_run_script_on_instance(
    BadUsbScript* bad_usb,
    const char* path,
    BadUsbRunResult* out) {
    memset(out, 0, sizeof(*out));
    memset(&bad_usb_test_hid, 0, sizeof(bad_usb_test_hid));

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool opened = storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING);

    if(opened) {
        bad_usb->st.line_nb = 0;
        bad_usb->st.line_cur = 0;
        bad_usb->st.error_line = 0;
        bad_usb->st.error[0] = '\0';
        bad_usb->buf_len = 0;
        bad_usb->buf_start = 0;
        bad_usb->file_end = false;
        bad_usb->repeat_cnt = 0;

        bool preloaded = ducky_script_preload(bad_usb, file);
        out->line_nb = bad_usb->st.line_nb;

        if(preloaded) {
            while(true) {
                int32_t ret = ducky_script_execute_next(bad_usb, file);
                if(ret == SCRIPT_STATE_END) {
                    break;
                } else if(ret == SCRIPT_STATE_ERROR) {
                    out->hit_error = true;
                    break;
                }
                out->commands_executed++;
            }

            out->line_cur = bad_usb->st.line_cur;
            out->error_line = bad_usb->st.error_line;
            strlcpy(out->error, bad_usb->st.error, sizeof(out->error));
            out->keys_pressed = bad_usb_test_hid.keys_pressed;
            out->first_key = bad_usb_test_hid.first_key;
            out->last_key = bad_usb_test_hid.last_key;
        }
        storage_file_close(file);
    }

    storage_file_free(file);
    storage_simply_remove(storage, path);
    furi_record_close(RECORD_STORAGE);
    return opened;
}

MU_TEST(bad_usb_empty_file_test) {
    const char* path = BAD_USB_TEST_PATH("empty");
    mu_check(bad_usb_test_write_file(path, "", 0));

    BadUsbRunResult res;
    mu_check(bad_usb_test_run_file(path, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(0, res.line_nb);
    mu_assert_int_eq(0, res.line_cur);
    mu_assert_int_eq(0, res.commands_executed);
    mu_assert_int_eq(0, res.keys_pressed);
    mu_assert_int_eq(1, res.preload_reads);
    mu_assert_int_eq(0, res.preload_eofs);
}

MU_TEST(bad_usb_missing_trailing_newline_test) {
    const char* path = BAD_USB_TEST_PATH("no_nl");
    const char* script = "STRING abc\nSTRING def";
    mu_check(bad_usb_test_write_file(path, script, strlen(script)));

    BadUsbRunResult res;
    mu_check(bad_usb_test_run_file(path, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.line_nb);
    mu_assert_int_eq(2, res.line_cur);
    mu_assert_int_eq(2, res.commands_executed);
    mu_assert_int_eq(6, res.keys_pressed);
    mu_assert_int_eq(1, res.preload_reads);
    mu_assert_int_eq(0, res.preload_eofs);
    mu_assert_int_eq(1, res.exec_reads);
    mu_assert_int_eq(1, res.exec_eofs);
}

MU_TEST(bad_usb_exact_512_bytes_test) {
    char* buf = malloc(512);
    mu_check(buf != NULL);

    for(size_t i = 0; i < 32; i++) {
        memcpy(buf + i * 16, "STRING 01234567\n", 16);
    }

    const char* path_nl = BAD_USB_TEST_PATH("512_nl");
    mu_check(bad_usb_test_write_file(path_nl, buf, 512));

    BadUsbRunResult res_nl;
    mu_check(bad_usb_test_run_file(path_nl, &res_nl));
    mu_check(!res_nl.hit_error);
    mu_assert_int_eq(32, res_nl.line_nb);
    mu_assert_int_eq(32, res_nl.line_cur);
    mu_assert_int_eq(32, res_nl.commands_executed);
    mu_assert_int_eq(32 * 8, res_nl.keys_pressed);
    mu_assert_int_eq(2, res_nl.preload_reads);
    mu_assert_int_eq(0, res_nl.preload_eofs);
    mu_assert_int_eq(2, res_nl.exec_reads);
    mu_assert_int_eq(1, res_nl.exec_eofs);

    /* Without trailing newline */
    buf[511] = '8';
    const char* path_no_nl = BAD_USB_TEST_PATH("512_no_nl");
    mu_check(bad_usb_test_write_file(path_no_nl, buf, 512));

    BadUsbRunResult res_no_nl;
    mu_check(bad_usb_test_run_file(path_no_nl, &res_no_nl));
    mu_check(!res_no_nl.hit_error);
    mu_assert_int_eq(32, res_no_nl.line_nb);
    mu_assert_int_eq(32, res_no_nl.line_cur);
    mu_assert_int_eq(32, res_no_nl.commands_executed);
    mu_assert_int_eq(31 * 8 + 9, res_no_nl.keys_pressed);
    mu_assert_int_eq(2, res_no_nl.preload_reads);
    mu_assert_int_eq(0, res_no_nl.preload_eofs);
    mu_assert_int_eq(2, res_no_nl.exec_reads);
    mu_assert_int_eq(1, res_no_nl.exec_eofs);

    free(buf);
}

MU_TEST(bad_usb_16kb_script_test) {
    const size_t total_size = 16384;
    char* buf = malloc(total_size);
    mu_check(buf != NULL);

    for(size_t i = 0; i < total_size / 16; i++) {
        memcpy(buf + i * 16, "STRING 01234567\n", 16);
    }

    const char* path = BAD_USB_TEST_PATH("16kb");
    mu_check(bad_usb_test_write_file(path, buf, total_size));

    BadUsbRunResult res;
    mu_check(bad_usb_test_run_file(path, &res));
    size_t total_ipc = res.preload_reads + res.preload_eofs + res.exec_reads + res.exec_eofs;

    mu_check(!res.hit_error);
    mu_assert_int_eq(1024, res.line_nb);
    mu_assert_int_eq(1024, res.line_cur);
    mu_assert_int_eq(1024, res.commands_executed);
    mu_assert_int_eq(1024 * 8, res.keys_pressed);
    mu_check(total_ipc <= 67);

    free(buf);
}

MU_TEST(bad_usb_ducky_lang_alias_test) {
    const char* path_de = BAD_USB_TEST_PATH("lang_de");
    const char* script_de = "DUCKY_LANG de\nSTRING zy\n";
    mu_check(bad_usb_test_write_file(path_de, script_de, strlen(script_de)));

    BadUsbRunResult res;
    mu_check(bad_usb_test_run_file(path_de, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Y, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_Z, res.last_key);

    const char* path_de_upper = BAD_USB_TEST_PATH("lang_de_upper");
    const char* script_de_upper = "DUCKY_LANG DE\nSTRING zy\n";
    mu_check(bad_usb_test_write_file(path_de_upper, script_de_upper, strlen(script_de_upper)));

    mu_check(bad_usb_test_run_file(path_de_upper, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Y, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_Z, res.last_key);

    const char* path_fr = BAD_USB_TEST_PATH("lang_fr");
    const char* script_fr = "DUCKY_LANG FR\nSTRING aq\n";
    mu_check(bad_usb_test_write_file(path_fr, script_fr, strlen(script_fr)));

    mu_check(bad_usb_test_run_file(path_fr, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Q, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_A, res.last_key);
}

MU_TEST(bad_usb_ducky_lang_direct_name_test) {
    const char* path_stem = BAD_USB_TEST_PATH("lang_fr_ch");
    const char* script_stem = "DUCKY_LANG fr-CH\nSTRING zy\n";
    mu_check(bad_usb_test_write_file(path_stem, script_stem, strlen(script_stem)));

    BadUsbRunResult res;
    mu_check(bad_usb_test_run_file(path_stem, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Y, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_Z, res.last_key);

    const char* path_kl = BAD_USB_TEST_PATH("lang_fr_ch_kl");
    const char* script_kl = "DUCKY_LANG fr-CH.kl\nSTRING zy\n";
    mu_check(bad_usb_test_write_file(path_kl, script_kl, strlen(script_kl)));

    mu_check(bad_usb_test_run_file(path_kl, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Y, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_Z, res.last_key);

    const char* path_colemak = BAD_USB_TEST_PATH("lang_colemak");
    const char* script_colemak = "DUCKY_LANG colemak.kl\nSTRING y\n";
    mu_check(bad_usb_test_write_file(path_colemak, script_colemak, strlen(script_colemak)));

    mu_check(bad_usb_test_run_file(path_colemak, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(1, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_O, res.first_key);
}

MU_TEST(bad_usb_ducky_lang_error_test) {
    BadUsbRunResult res;

    const char* path_missing = BAD_USB_TEST_PATH("lang_missing");
    const char* script_missing = "DUCKY_LANG nonexistent\nSTRING abc\n";
    mu_check(bad_usb_test_write_file(path_missing, script_missing, strlen(script_missing)));
    mu_check(bad_usb_test_run_file(path_missing, &res));
    mu_check(res.hit_error);
    mu_assert_int_eq(1, res.error_line);
    mu_assert_int_eq(0, res.keys_pressed);
    mu_check(strstr(res.error, "Invalid layout") != NULL);

    const char* path_empty = BAD_USB_TEST_PATH("lang_empty");
    const char* script_empty = "REM comment\nDUCKY_LANG\nSTRING abc\n";
    mu_check(bad_usb_test_write_file(path_empty, script_empty, strlen(script_empty)));
    mu_check(bad_usb_test_run_file(path_empty, &res));
    mu_check(res.hit_error);
    mu_assert_int_eq(2, res.error_line);
    mu_assert_int_eq(0, res.keys_pressed);
    mu_check(strstr(res.error, "Invalid layout") != NULL);

    const char* path_trav = BAD_USB_TEST_PATH("lang_trav");
    const char* script_trav = "DUCKY_LANG ../en-US\nSTRING abc\n";
    mu_check(bad_usb_test_write_file(path_trav, script_trav, strlen(script_trav)));
    mu_check(bad_usb_test_run_file(path_trav, &res));
    mu_check(res.hit_error);
    mu_assert_int_eq(1, res.error_line);
    mu_assert_int_eq(0, res.keys_pressed);
    mu_check(strstr(res.error, "Invalid layout") != NULL);

    const char* path_slash = BAD_USB_TEST_PATH("lang_slash");
    const char* script_slash = "DUCKY_LANG /en-US\nSTRING abc\n";
    mu_check(bad_usb_test_write_file(path_slash, script_slash, strlen(script_slash)));
    mu_check(bad_usb_test_run_file(path_slash, &res));
    mu_check(res.hit_error);
    mu_assert_int_eq(1, res.error_line);
    mu_assert_int_eq(0, res.keys_pressed);
    mu_check(strstr(res.error, "Invalid layout") != NULL);
}

MU_TEST(bad_usb_ducky_lang_restore_test) {
    BadUsbScript* bad_usb = malloc(sizeof(BadUsbScript));
    mu_check(bad_usb != NULL);
    memset(bad_usb, 0, sizeof(BadUsbScript));

    BadUsbHidInterface iface = BadUsbHidInterfaceUsb;
    BadUsbHidConfig cfg;
    memset(&cfg, 0, sizeof(cfg));

    bad_usb->interface = &iface;
    bad_usb->hid_cfg = &cfg;
    bad_usb->load_id_cfg = false;
    bad_usb->hid = &bad_usb_test_hid_api;
    bad_usb->line = furi_string_alloc();
    bad_usb->line_prev = furi_string_alloc();
    bad_usb->string_print = furi_string_alloc();
    bad_usb_script_set_default_keyboard_layout(bad_usb);

    FuriString* fr_layout = furi_string_alloc_set(BAD_USB_APP_PATH_LAYOUT_FOLDER "/fr-FR.kl");
    bad_usb_script_set_keyboard_layout(bad_usb, fr_layout);
    furi_string_free(fr_layout);

    /* Run 1: override layout with DUCKY_LANG de */
    const char* path1 = BAD_USB_TEST_PATH("lang_restore_1");
    const char* script1 = "DUCKY_LANG de\nSTRING az\n";
    mu_check(bad_usb_test_write_file(path1, script1, strlen(script1)));

    BadUsbRunResult res;
    mu_check(bad_usb_test_run_script_on_instance(bad_usb, path1, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_A, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_Y, res.last_key);
    mu_check(memcmp(bad_usb->layout, bad_usb->layout_default, sizeof(bad_usb->layout)) == 0);

    /* Run 2: without DUCKY_LANG, user's configured fr-FR layout must be active */
    const char* path2 = BAD_USB_TEST_PATH("lang_restore_2");
    const char* script2 = "STRING az\n";
    mu_check(bad_usb_test_write_file(path2, script2, strlen(script2)));

    mu_check(bad_usb_test_run_script_on_instance(bad_usb, path2, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(2, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Q, res.first_key);
    mu_assert_int_eq(HID_KEYBOARD_W, res.last_key);

    /* Run 3: error after DUCKY_LANG de must also restore fr-FR layout */
    const char* path3 = BAD_USB_TEST_PATH("lang_restore_3");
    const char* script3 = "DUCKY_LANG de\nDUCKY_LANG nonexistent\nSTRING a\n";
    mu_check(bad_usb_test_write_file(path3, script3, strlen(script3)));

    mu_check(bad_usb_test_run_script_on_instance(bad_usb, path3, &res));
    mu_check(res.hit_error);
    mu_assert_int_eq(2, res.error_line);
    mu_assert_int_eq(0, res.keys_pressed);
    mu_check(memcmp(bad_usb->layout, bad_usb->layout_default, sizeof(bad_usb->layout)) == 0);

    const char* path4 = BAD_USB_TEST_PATH("lang_restore_4");
    const char* script4 = "STRING a\n";
    mu_check(bad_usb_test_write_file(path4, script4, strlen(script4)));

    mu_check(bad_usb_test_run_script_on_instance(bad_usb, path4, &res));
    mu_check(!res.hit_error);
    mu_assert_int_eq(1, res.keys_pressed);
    mu_assert_int_eq(HID_KEYBOARD_Q, res.first_key);

    furi_string_free(bad_usb->line);
    furi_string_free(bad_usb->line_prev);
    furi_string_free(bad_usb->string_print);
    free(bad_usb);
}

MU_TEST_SUITE(bad_usb_suite) {
    MU_RUN_TEST(bad_usb_empty_file_test);
    MU_RUN_TEST(bad_usb_missing_trailing_newline_test);
    MU_RUN_TEST(bad_usb_exact_512_bytes_test);
    MU_RUN_TEST(bad_usb_16kb_script_test);
    MU_RUN_TEST(bad_usb_ducky_lang_alias_test);
    MU_RUN_TEST(bad_usb_ducky_lang_direct_name_test);
    MU_RUN_TEST(bad_usb_ducky_lang_error_test);
    MU_RUN_TEST(bad_usb_ducky_lang_restore_test);
}

int run_minunit_test_bad_usb(void) {
    MU_RUN_SUITE(bad_usb_suite);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_bad_usb)

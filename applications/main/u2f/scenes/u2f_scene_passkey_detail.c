#include "../u2f_app_i.h"

#include <datetime/datetime.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define U2F_PASSKEY_DETAIL_BUF_SIZE 1024U

enum {
    PasskeyDetailDelete = 100,
};

static void
    u2f_scene_passkey_detail_append(char* buf, size_t cap, size_t* pos, const char* fmt, ...) {
    if(*pos >= cap) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(buf + *pos, cap - *pos, fmt, args);
    va_end(args);
    if(written > 0) {
        size_t avail = cap - *pos - 1;
        *pos += ((size_t)written < avail) ? (size_t)written : avail;
    }
}

static void u2f_scene_passkey_detail_append_hex(
    char* buf,
    size_t cap,
    size_t* pos,
    const uint8_t* data,
    size_t len,
    size_t max_len) {
    static const char hex_digits[] = "0123456789abcdef";
    if(len == 0) {
        u2f_scene_passkey_detail_append(buf, cap, pos, "(none)");
        return;
    }
    if(len > max_len) {
        len = max_len;
    }
    for(size_t i = 0; i < len; i++) {
        if(*pos + 2 >= cap) {
            break;
        }
        buf[(*pos)++] = hex_digits[(data[i] >> 4) & 0x0FU];
        buf[(*pos)++] = hex_digits[data[i] & 0x0FU];
    }
    if(*pos < cap) {
        buf[*pos] = '\0';
    }
}

static void u2f_scene_passkey_detail_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PasskeyDetailDelete);
    }
}

void u2f_scene_passkey_detail_on_enter(void* context) {
    U2fApp* app = context;
    widget_reset(app->widget);

    if(!app->fido2_engine || app->selected_passkey >= app->fido2_engine->store.count) {
        scene_manager_previous_scene(app->scene_manager);
        return;
    }

    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    char* info = malloc(U2F_PASSKEY_DETAIL_BUF_SIZE);
    if(rec && info &&
       passkey_store_load_by_index(
           &app->fido2_engine->store, app->fido2_engine->store_dir, app->selected_passkey, rec)) {
        size_t pos = 0;
        info[0] = '\0';

        u2f_scene_passkey_detail_append(
            info,
            U2F_PASSKEY_DETAIL_BUF_SIZE,
            &pos,
            "RP: %s\nDisplay: %s\nUser: %s\nUser ID: ",
            rec->rp_id[0] ? rec->rp_id : "(none)",
            rec->user_display_name[0] ? rec->user_display_name : "(none)",
            rec->user_name[0] ? rec->user_name : "(none)");
        u2f_scene_passkey_detail_append_hex(
            info,
            U2F_PASSKEY_DETAIL_BUF_SIZE,
            &pos,
            rec->user_id,
            rec->user_id_len,
            sizeof(rec->user_id));

        u2f_scene_passkey_detail_append(info, U2F_PASSKEY_DETAIL_BUF_SIZE, &pos, "\nCred ID: ");
        u2f_scene_passkey_detail_append_hex(
            info,
            U2F_PASSKEY_DETAIL_BUF_SIZE,
            &pos,
            rec->credential_id,
            rec->credential_id_len,
            sizeof(rec->credential_id));

        if(rec->created_at != 0) {
            DateTime dt = {0};
            datetime_timestamp_to_datetime(rec->created_at, &dt);
            u2f_scene_passkey_detail_append(
                info,
                U2F_PASSKEY_DETAIL_BUF_SIZE,
                &pos,
                "\nCreated: %04u-%02u-%02u %02u:%02u UTC",
                (unsigned)dt.year,
                (unsigned)dt.month,
                (unsigned)dt.day,
                (unsigned)dt.hour,
                (unsigned)dt.minute);
        } else {
            u2f_scene_passkey_detail_append(
                info, U2F_PASSKEY_DETAIL_BUF_SIZE, &pos, "\nCreated: (unknown)");
        }

        u2f_scene_passkey_detail_append(
            info,
            U2F_PASSKEY_DETAIL_BUF_SIZE,
            &pos,
            "\nType: %s\nProtect: L%u%s",
            rec->resident_key ? "Discoverable" : "Non-resident",
            (unsigned)rec->cred_protect,
            rec->hmac_secret ? " +hmac" : "");

        widget_add_text_scroll_element(app->widget, 0, 0, 128, 50, info);
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Delete", u2f_scene_passkey_detail_btn_cb, app);
    } else {
        widget_add_string_element(
            app->widget, 64, 24, AlignCenter, AlignCenter, FontSecondary, "Failed to load");
    }
    free(info);
    free(rec);

    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

bool u2f_scene_passkey_detail_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event == PasskeyDetailDelete) {
        scene_manager_next_scene(app->scene_manager, U2fScenePasskeyDelete);
        return true;
    }
    return false;
}

void u2f_scene_passkey_detail_on_exit(void* context) {
    U2fApp* app = context;
    widget_reset(app->widget);
}

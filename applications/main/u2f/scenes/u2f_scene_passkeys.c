#include "../u2f_app_i.h"

#include <ctype.h>
#include <stdio.h>

enum {
    PasskeysEvtSelectBase = 700,
    PasskeysItemSearch = UINT32_MAX - 2,
    PasskeysItemClearFilter = UINT32_MAX - 1,
    PasskeysItemNone = UINT32_MAX,
};

static int u2f_passkeys_strcasecmp(const char* a, const char* b) {
    while(*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if(ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool u2f_passkeys_contains_ci(const char* haystack, const char* needle) {
    if(!needle || needle[0] == '\0') {
        return true;
    }
    if(!haystack || haystack[0] == '\0') {
        return false;
    }

    for(const char* h = haystack; *h != '\0'; h++) {
        const char* hi = h;
        const char* ni = needle;
        while(*hi != '\0' && *ni != '\0' &&
              tolower((unsigned char)*hi) == tolower((unsigned char)*ni)) {
            hi++;
            ni++;
        }
        if(*ni == '\0') {
            return true;
        }
    }
    return false;
}

static int u2f_passkeys_compare_entries(
    const Fido2CredentialStore* store,
    uint16_t idx_a,
    uint16_t idx_b) {
    const Fido2CredentialIndexEntry* a = &store->entries[idx_a];
    const Fido2CredentialIndexEntry* b = &store->entries[idx_b];

    int cmp = u2f_passkeys_strcasecmp(a->rp_id, b->rp_id);
    if(cmp != 0) {
        return cmp;
    }

    cmp = u2f_passkeys_strcasecmp(a->user_name, b->user_name);
    if(cmp != 0) {
        return cmp;
    }

    if(idx_a < idx_b) {
        return -1;
    }
    if(idx_a > idx_b) {
        return 1;
    }
    return 0;
}

static void u2f_scene_passkeys_callback(void* context, uint32_t index) {
    U2fApp* app = context;
    if(index < FIDO2_MAX_CREDENTIALS) {
        app->selected_passkey = (uint16_t)index;
        view_dispatcher_send_custom_event(app->view_dispatcher, PasskeysEvtSelectBase + index);
    } else {
        view_dispatcher_send_custom_event(app->view_dispatcher, index);
    }
}

static void u2f_scene_passkeys_populate(U2fApp* app) {
    submenu_reset(app->submenu);

    size_t count = app->fido2_engine ? app->fido2_engine->store.count : 0;
    if(count > FIDO2_MAX_CREDENTIALS) {
        count = FIDO2_MAX_CREDENTIALS;
    }

    if(count == 0) {
        app->selected_passkey = 0;
        app->passkey_search_query[0] = '\0';
        char header[32];
        snprintf(header, sizeof(header), "Passkeys (0/%u)", FIDO2_MAX_CREDENTIALS);
        submenu_set_header(app->submenu, header);
        submenu_add_item(app->submenu, "(No passkeys stored)", PasskeysItemNone, NULL, app);
        return;
    }

    if(app->selected_passkey >= count) {
        app->selected_passkey = 0;
    }

    const Fido2CredentialStore* store = &app->fido2_engine->store;
    bool has_filter = app->passkey_search_query[0] != '\0';

    uint16_t sorted[FIDO2_MAX_CREDENTIALS];
    size_t match_count = 0;
    for(size_t i = 0; i < count; i++) {
        const Fido2CredentialIndexEntry* e = &store->entries[i];
        if(!has_filter || u2f_passkeys_contains_ci(e->rp_id, app->passkey_search_query) ||
           u2f_passkeys_contains_ci(e->user_name, app->passkey_search_query)) {
            sorted[match_count++] = (uint16_t)i;
        }
    }

    for(size_t i = 1; i < match_count; i++) {
        uint16_t key = sorted[i];
        size_t j = i;
        while(j > 0 && u2f_passkeys_compare_entries(store, sorted[j - 1], key) > 0) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = key;
    }

    char header[32];
    if(has_filter) {
        snprintf(
            header,
            sizeof(header),
            "Passkeys %u (%u/%u)",
            (unsigned)match_count,
            (unsigned)count,
            FIDO2_MAX_CREDENTIALS);
    } else {
        snprintf(
            header, sizeof(header), "Passkeys (%u/%u)", (unsigned)count, FIDO2_MAX_CREDENTIALS);
    }
    submenu_set_header(app->submenu, header);

    if(has_filter) {
        submenu_add_item(
            app->submenu,
            "Clear filter",
            PasskeysItemClearFilter,
            u2f_scene_passkeys_callback,
            app);
    }
    submenu_add_item(
        app->submenu, "Search...", PasskeysItemSearch, u2f_scene_passkeys_callback, app);

    if(match_count == 0) {
        submenu_add_item(app->submenu, "(No matching passkeys)", PasskeysItemNone, NULL, app);
        return;
    }

    for(size_t i = 0; i < match_count; i++) {
        uint16_t raw_idx = sorted[i];
        const Fido2CredentialIndexEntry* e = &store->entries[raw_idx];
        char label[64];
        if(e->user_name[0]) {
            snprintf(label, sizeof(label), "%.22s (%.14s)", e->rp_id, e->user_name);
        } else {
            snprintf(label, sizeof(label), "%.38s", e->rp_id);
        }
        submenu_add_item(app->submenu, label, (uint32_t)raw_idx, u2f_scene_passkeys_callback, app);
    }
}

void u2f_scene_passkeys_on_enter(void* context) {
    U2fApp* app = context;
    u2f_scene_passkeys_populate(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewSubmenu);
}

bool u2f_scene_passkeys_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeBack) {
        app->passkey_search_query[0] = '\0';
        return false;
    }
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == U2fCustomEventConnect) {
            app->usb_connected = true;
            return true;
        } else if(event.event == U2fCustomEventDisconnect) {
            app->usb_connected = false;
            app->management_unlocked = false;
            return true;
        } else if(event.event == PasskeysItemSearch) {
            scene_manager_next_scene(app->scene_manager, U2fScenePasskeySearch);
            return true;
        } else if(event.event == PasskeysItemClearFilter) {
            app->passkey_search_query[0] = '\0';
            u2f_scene_passkeys_populate(app);
            return true;
        } else if(
            event.event >= PasskeysEvtSelectBase &&
            event.event < PasskeysEvtSelectBase + FIDO2_MAX_CREDENTIALS) {
            uint16_t idx = (uint16_t)(event.event - PasskeysEvtSelectBase);
            if(app->fido2_engine && idx < app->fido2_engine->store.count) {
                app->selected_passkey = idx;
                scene_manager_next_scene(app->scene_manager, U2fScenePasskeyDetail);
                return true;
            }
        }
    }
    return false;
}

void u2f_scene_passkeys_on_exit(void* context) {
    U2fApp* app = context;
    submenu_reset(app->submenu);
}

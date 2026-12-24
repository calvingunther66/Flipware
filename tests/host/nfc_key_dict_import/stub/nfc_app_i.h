#pragma once

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/keys_dict.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <helpers/nfc_custom_event.h>
#include <helpers/nfc_key_dict.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NFC_TEXT_STORE_SIZE 128
#define NFC_APP_FOLDER      EXT_PATH("nfc")

#ifndef FURI_BIT
#define FURI_BIT(x, n) (((x) >> (n)) & 1)
#endif

#define NFC_APP_MF_CLASSIC_DICT_USER_PATH   (NFC_APP_FOLDER "/assets/mf_classic_dict_user.nfc")
#define NFC_APP_MF_CLASSIC_DICT_SYSTEM_PATH (NFC_APP_FOLDER "/assets/mf_classic_dict.nfc")

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;

typedef struct Icon {
    int dummy;
} Icon;

extern const Icon I_Keychain_39x36;
extern const Icon I_WarningDolphinFlip_45x42;

typedef struct NotificationSequence {
    int id;
} NotificationSequence;

extern const NotificationSequence sequence_success;
extern const NotificationSequence sequence_error;

typedef enum {
    DolphinDeedNfcKeyAdd = 1,
} DolphinDeed;

typedef enum {
    SceneManagerEventTypeCustom,
    SceneManagerEventTypeBack,
    SceneManagerEventTypeTick,
} SceneManagerEventType;

typedef struct {
    SceneManagerEventType type;
    uint32_t event;
} SceneManagerEvent;

typedef enum {
    NfcViewPopup = 1,
} NfcView;

typedef struct ViewDispatcher ViewDispatcher;
typedef struct SceneManager SceneManager;
typedef struct NotificationApp NotificationApp;
typedef struct Popup Popup;
typedef struct NfcDevice NfcDevice;

typedef void (*PopupCallback)(void* context);

typedef struct {
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    NotificationApp* notifications;
    Popup* popup;
    NfcDevice* nfc_device;
    char text_store[NFC_TEXT_STORE_SIZE + 1];
} NfcApp;

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol);
void nfc_text_store_set(NfcApp* nfc, const char* text, ...);
void nfc_text_store_clear(NfcApp* nfc);

void dolphin_deed(DolphinDeed deed);
void notification_message(NotificationApp* app, const NotificationSequence* sequence);

bool scene_manager_previous_scene(SceneManager* scene_manager);
void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event);
void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id);

void popup_set_icon(Popup* popup, uint8_t x, uint8_t y, const Icon* icon);
void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical);
void popup_set_text(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical);
void popup_set_timeout(Popup* popup, uint32_t timeout_in_ms);
void popup_set_context(Popup* popup, void* context);
void popup_set_callback(Popup* popup, PopupCallback callback);
void popup_enable_timeout(Popup* popup);
void popup_reset(Popup* popup);

void nfc_scene_key_dict_import_on_enter(void* context);
bool nfc_scene_key_dict_import_on_event(void* context, SceneManagerEvent event);
void nfc_scene_key_dict_import_on_exit(void* context);

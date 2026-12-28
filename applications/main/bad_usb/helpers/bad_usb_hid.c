#include "bad_usb_hid.h"
#include "ble_hid_ext_profile.h"
#include <bt/bt_service/bt.h>
#include <bt/bt_service/bt_i.h>
#include <storage/storage.h>
#include <coproc/coproc_hid.h>

#define TAG "BadUSB HID"

#define HID_BT_KEYS_STORAGE_NAME ".bt_hid.keys"

void hid_usb_adjust_config(BadUsbHidConfig* hid_cfg) {
    if(hid_cfg->usb.vid == 0) hid_cfg->usb.vid = HID_VID_DEFAULT;
    if(hid_cfg->usb.pid == 0) hid_cfg->usb.pid = HID_PID_DEFAULT;
}

void* hid_usb_init(BadUsbHidConfig* hid_cfg) {
    FuriHalUsbInterface* usb_if_prev = furi_hal_usb_get_config();
    furi_hal_usb_unlock();
    hid_usb_adjust_config(hid_cfg);
    furi_check(furi_hal_usb_set_config(&usb_hid, &hid_cfg->usb));
    return usb_if_prev;
}

void hid_usb_deinit(void* inst) {
    FuriHalUsbInterface* usb_if_prev = inst;
    furi_check(furi_hal_usb_set_config(usb_if_prev, NULL));
}

void hid_usb_set_state_callback(void* inst, HidStateCallback cb, void* context) {
    UNUSED(inst);
    furi_hal_hid_set_state_callback(cb, context);
}

bool hid_usb_is_connected(void* inst) {
    UNUSED(inst);
    return furi_hal_hid_is_connected();
}

bool hid_usb_kb_press(void* inst, uint16_t button) {
    UNUSED(inst);
    return furi_hal_hid_kb_press(button);
}

bool hid_usb_kb_release(void* inst, uint16_t button) {
    UNUSED(inst);
    return furi_hal_hid_kb_release(button);
}

bool hid_usb_mouse_press(void* inst, uint8_t button) {
    UNUSED(inst);
    return furi_hal_hid_mouse_press(button);
}

bool hid_usb_mouse_release(void* inst, uint8_t button) {
    UNUSED(inst);
    return furi_hal_hid_mouse_release(button);
}

bool hid_usb_mouse_scroll(void* inst, int8_t delta) {
    UNUSED(inst);
    return furi_hal_hid_mouse_scroll(delta);
}

bool hid_usb_mouse_move(void* inst, int8_t dx, int8_t dy) {
    UNUSED(inst);
    return furi_hal_hid_mouse_move(dx, dy);
}

bool hid_usb_mouse_release_all(void* inst) {
    UNUSED(inst);
    return furi_hal_hid_mouse_release(0);
}

bool hid_usb_consumer_press(void* inst, uint16_t button) {
    UNUSED(inst);
    return furi_hal_hid_consumer_key_press(button);
}

bool hid_usb_consumer_release(void* inst, uint16_t button) {
    UNUSED(inst);
    return furi_hal_hid_consumer_key_release(button);
}

bool hid_usb_release_all(void* inst) {
    UNUSED(inst);
    bool state = furi_hal_hid_kb_release_all();
    state &= furi_hal_hid_consumer_key_release_all();
    state &= hid_usb_mouse_release_all(inst);
    return state;
}

uint8_t hid_usb_get_led_state(void* inst) {
    UNUSED(inst);
    return furi_hal_hid_get_led_state();
}

static const BadUsbHidApi hid_api_usb = {
    .adjust_config = hid_usb_adjust_config,
    .init = hid_usb_init,
    .deinit = hid_usb_deinit,
    .set_state_callback = hid_usb_set_state_callback,
    .is_connected = hid_usb_is_connected,

    .kb_press = hid_usb_kb_press,
    .kb_release = hid_usb_kb_release,
    .mouse_press = hid_usb_mouse_press,
    .mouse_release = hid_usb_mouse_release,
    .mouse_scroll = hid_usb_mouse_scroll,
    .mouse_move = hid_usb_mouse_move,
    .consumer_press = hid_usb_consumer_press,
    .consumer_release = hid_usb_consumer_release,
    .release_all = hid_usb_release_all,
    .get_led_state = hid_usb_get_led_state,
};

typedef struct {
    Bt* bt;
    FuriHalBleProfileBase* profile;
    HidStateCallback state_callback;
    void* callback_context;
    bool is_connected;
} BleHidInstance;

static void hid_ble_connection_status_callback(BtStatus status, void* context) {
    furi_assert(context);
    BleHidInstance* ble_hid = context;
    ble_hid->is_connected = (status == BtStatusConnected);
    if(ble_hid->state_callback) {
        ble_hid->state_callback(ble_hid->is_connected, ble_hid->callback_context);
    }
}

void hid_ble_adjust_config(BadUsbHidConfig* hid_cfg) {
    const uint8_t* normal_mac = furi_hal_version_get_ble_mac();
    uint8_t empty_mac[GAP_MAC_ADDR_SIZE] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    uint8_t default_mac[GAP_MAC_ADDR_SIZE] = {0x6c, 0x7a, 0xd8, 0xac, 0x57, 0x72}; // furi_hal_bt
    if(memcmp(hid_cfg->ble.mac, empty_mac, sizeof(hid_cfg->ble.mac)) == 0 ||
       memcmp(hid_cfg->ble.mac, normal_mac, sizeof(hid_cfg->ble.mac)) == 0 ||
       memcmp(hid_cfg->ble.mac, default_mac, sizeof(hid_cfg->ble.mac)) == 0) {
        // Derive badusb MAC from Flipper MAC
        memcpy(hid_cfg->ble.mac, normal_mac, sizeof(hid_cfg->ble.mac));
        hid_cfg->ble.mac[2]++;
        uint16_t badusb_mac_xor = 0x0002;
        hid_cfg->ble.mac[0] ^= badusb_mac_xor;
        hid_cfg->ble.mac[1] ^= badusb_mac_xor >> 8;
    }

    if(hid_cfg->ble.name[0] == '\0') {
        // Derive badusb name from Flipper name
        const char* badusb_device_name_prefix = "BadKB";
        snprintf(
            hid_cfg->ble.name,
            sizeof(hid_cfg->ble.name),
            "%s %s",
            badusb_device_name_prefix,
            furi_hal_version_get_name_ptr());
    }

    if(hid_cfg->ble.pairing >= GapPairingCount) {
        hid_cfg->ble.pairing = GapPairingPinCodeVerifyYesNo;
    }
}

void* hid_ble_init(BadUsbHidConfig* hid_cfg) {
    BleHidInstance* ble_hid = malloc(sizeof(BleHidInstance));
    ble_hid->bt = furi_record_open(RECORD_BT);
    ble_hid->bt->suppress_pin_screen = true;
    bt_disconnect(ble_hid->bt);

    // Wait 2nd core to update nvm storage
    furi_delay_ms(200);

    bt_keys_storage_set_storage_path(ble_hid->bt, APP_DATA_PATH(HID_BT_KEYS_STORAGE_NAME));

    hid_ble_adjust_config(hid_cfg);
    ble_hid->profile = bt_profile_start(ble_hid->bt, ble_profile_hid_ext, &hid_cfg->ble);
    furi_check(ble_hid->profile);

    furi_hal_bt_start_advertising();

    bt_set_status_changed_callback(ble_hid->bt, hid_ble_connection_status_callback, ble_hid);

    return ble_hid;
}

void hid_ble_deinit(void* inst) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);

    bt_set_status_changed_callback(ble_hid->bt, NULL, NULL);
    bt_disconnect(ble_hid->bt);

    // Wait 2nd core to update nvm storage
    furi_delay_ms(200);
    bt_keys_storage_set_default_path(ble_hid->bt);

    furi_check(bt_profile_restore_default(ble_hid->bt));
    ble_hid->bt->suppress_pin_screen = false;
    furi_record_close(RECORD_BT);
    free(ble_hid);
}

void hid_ble_set_state_callback(void* inst, HidStateCallback cb, void* context) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    ble_hid->state_callback = cb;
    ble_hid->callback_context = context;
}

bool hid_ble_is_connected(void* inst) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_hid->is_connected;
}

bool hid_ble_kb_press(void* inst, uint16_t button) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_kb_press(ble_hid->profile, button);
}

bool hid_ble_kb_release(void* inst, uint16_t button) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_kb_release(ble_hid->profile, button);
}

bool hid_ble_mouse_press(void* inst, uint8_t button) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_mouse_press(ble_hid->profile, button);
}
bool hid_ble_mouse_release(void* inst, uint8_t button) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_mouse_release(ble_hid->profile, button);
}
bool hid_ble_mouse_scroll(void* inst, int8_t delta) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_mouse_scroll(ble_hid->profile, delta);
}
bool hid_ble_mouse_move(void* inst, int8_t dx, int8_t dy) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_mouse_move(ble_hid->profile, dx, dy);
}

bool hid_ble_consumer_press(void* inst, uint16_t button) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_consumer_key_press(ble_hid->profile, button);
}

bool hid_ble_consumer_release(void* inst, uint16_t button) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    return ble_profile_hid_consumer_key_release(ble_hid->profile, button);
}

bool hid_ble_release_all(void* inst) {
    BleHidInstance* ble_hid = inst;
    furi_assert(ble_hid);
    bool state = ble_profile_hid_kb_release_all(ble_hid->profile);
    state &= ble_profile_hid_consumer_key_release_all(ble_hid->profile);
    state &= ble_profile_hid_mouse_release_all(ble_hid->profile);
    return state;
}

uint8_t hid_ble_get_led_state(void* inst) {
    UNUSED(inst);
    FURI_LOG_W(TAG, "hid_ble_get_led_state not implemented");
    return 0;
}

static const BadUsbHidApi hid_api_ble = {
    .adjust_config = hid_ble_adjust_config,
    .init = hid_ble_init,
    .deinit = hid_ble_deinit,
    .set_state_callback = hid_ble_set_state_callback,
    .is_connected = hid_ble_is_connected,

    .kb_press = hid_ble_kb_press,
    .kb_release = hid_ble_kb_release,
    .mouse_press = hid_ble_mouse_press,
    .mouse_release = hid_ble_mouse_release,
    .mouse_scroll = hid_ble_mouse_scroll,
    .mouse_move = hid_ble_mouse_move,
    .consumer_press = hid_ble_consumer_press,
    .consumer_release = hid_ble_consumer_release,
    .release_all = hid_ble_release_all,
    .get_led_state = hid_ble_get_led_state,
};

typedef struct {
    Coproc* coproc;
    FuriThread* thread; // Asks the module for its computer, now and then
    HidStateCallback state_callback;
    void* callback_context;
    bool is_connected;
} VgmHidInstance;

#define HID_VGM_POLL_MS 500

static int32_t hid_vgm_poll_thread(void* context) {
    VgmHidInstance* vgm_hid = context;
    do {
        const bool connected = coproc_hid_is_connected(vgm_hid->coproc);
        if(connected != vgm_hid->is_connected) {
            vgm_hid->is_connected = connected;
            if(vgm_hid->state_callback) {
                vgm_hid->state_callback(connected, vgm_hid->callback_context);
            }
        }
    } while(furi_thread_flags_wait(1, FuriFlagWaitAny, HID_VGM_POLL_MS) ==
            (uint32_t)FuriFlagErrorTimeout);
    return 0;
}

void hid_vgm_adjust_config(BadUsbHidConfig* hid_cfg) {
    UNUSED(hid_cfg);
}

void* hid_vgm_init(BadUsbHidConfig* hid_cfg) {
    UNUSED(hid_cfg);
    VgmHidInstance* vgm_hid = malloc(sizeof(VgmHidInstance));
    vgm_hid->coproc = furi_record_open(RECORD_COPROC);
    vgm_hid->is_connected = coproc_hid_is_connected(vgm_hid->coproc);
    vgm_hid->thread = furi_thread_alloc_ex("BadUsbVgm", 1536, hid_vgm_poll_thread, vgm_hid);
    furi_thread_start(vgm_hid->thread);
    return vgm_hid;
}

void hid_vgm_deinit(void* inst) {
    VgmHidInstance* vgm_hid = inst;
    furi_assert(vgm_hid);
    furi_thread_flags_set(furi_thread_get_id(vgm_hid->thread), 1);
    furi_thread_join(vgm_hid->thread);
    furi_thread_free(vgm_hid->thread);
    furi_record_close(RECORD_COPROC);
    free(vgm_hid);
}

void hid_vgm_set_state_callback(void* inst, HidStateCallback cb, void* context) {
    VgmHidInstance* vgm_hid = inst;
    furi_assert(vgm_hid);
    FURI_CRITICAL_ENTER();
    vgm_hid->state_callback = cb;
    vgm_hid->callback_context = context;
    FURI_CRITICAL_EXIT();
}

bool hid_vgm_is_connected(void* inst) {
    VgmHidInstance* vgm_hid = inst;
    furi_assert(vgm_hid);
    return vgm_hid->is_connected;
}

bool hid_vgm_kb_press(void* inst, uint16_t button) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_key(vgm_hid->coproc, button, true);
}

bool hid_vgm_kb_release(void* inst, uint16_t button) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_key(vgm_hid->coproc, button, false);
}

bool hid_vgm_mouse_press(void* inst, uint8_t button) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_mouse_button(vgm_hid->coproc, button, true);
}

bool hid_vgm_mouse_release(void* inst, uint8_t button) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_mouse_button(vgm_hid->coproc, button, false);
}

bool hid_vgm_mouse_scroll(void* inst, int8_t delta) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_mouse_scroll(vgm_hid->coproc, delta);
}

bool hid_vgm_mouse_move(void* inst, int8_t dx, int8_t dy) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_mouse_move(vgm_hid->coproc, dx, dy);
}

bool hid_vgm_consumer_press(void* inst, uint16_t button) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_consumer(vgm_hid->coproc, button, true);
}

bool hid_vgm_consumer_release(void* inst, uint16_t button) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_consumer(vgm_hid->coproc, button, false);
}

bool hid_vgm_release_all(void* inst) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_release_all(vgm_hid->coproc);
}

uint8_t hid_vgm_get_led_state(void* inst) {
    VgmHidInstance* vgm_hid = inst;
    return coproc_hid_leds(vgm_hid->coproc);
}

static const BadUsbHidApi hid_api_vgm = {
    .adjust_config = hid_vgm_adjust_config,
    .init = hid_vgm_init,
    .deinit = hid_vgm_deinit,
    .set_state_callback = hid_vgm_set_state_callback,
    .is_connected = hid_vgm_is_connected,

    .kb_press = hid_vgm_kb_press,
    .kb_release = hid_vgm_kb_release,
    .mouse_press = hid_vgm_mouse_press,
    .mouse_release = hid_vgm_mouse_release,
    .mouse_scroll = hid_vgm_mouse_scroll,
    .mouse_move = hid_vgm_mouse_move,
    .consumer_press = hid_vgm_consumer_press,
    .consumer_release = hid_vgm_consumer_release,
    .release_all = hid_vgm_release_all,
    .get_led_state = hid_vgm_get_led_state,
};

const BadUsbHidApi* bad_usb_hid_get_interface(BadUsbHidInterface interface) {
    if(interface == BadUsbHidInterfaceUsb) {
        return &hid_api_usb;
    } else if(interface == BadUsbHidInterfaceVgm) {
        return &hid_api_vgm;
    } else {
        return &hid_api_ble;
    }
}

const char* bad_usb_hid_get_interface_name(BadUsbHidInterface interface) {
    static const char* const names[] = {
        [BadUsbHidInterfaceUsb] = "USB",
        [BadUsbHidInterfaceBle] = "BLE",
        [BadUsbHidInterfaceVgm] = "VGM",
    };
    return names[interface];
}

BadUsbHidInterface bad_usb_hid_get_next_interface(BadUsbHidInterface interface) {
    if(interface == BadUsbHidInterfaceUsb) return BadUsbHidInterfaceBle;
    if(interface == BadUsbHidInterfaceVgm) return BadUsbHidInterfaceUsb;
    Coproc* coproc = furi_record_open(RECORD_COPROC);
    const bool vgm = coproc_supports(coproc, CoprocTaskHidInject);
    furi_record_close(RECORD_COPROC);
    return vgm ? BadUsbHidInterfaceVgm : BadUsbHidInterfaceUsb;
}

void bad_usb_hid_ble_remove_pairing(void) {
    Bt* bt = furi_record_open(RECORD_BT);
    bt_disconnect(bt);

    // Wait 2nd core to update nvm storage
    furi_delay_ms(200);

    furi_hal_bt_stop_advertising();

    bt_keys_storage_set_storage_path(bt, APP_DATA_PATH(HID_BT_KEYS_STORAGE_NAME));
    bt_forget_bonded_devices(bt);

    // Wait 2nd core to update nvm storage
    furi_delay_ms(200);
    bt_keys_storage_set_default_path(bt);

    furi_check(bt_profile_restore_default(bt));
    furi_record_close(RECORD_BT);
}

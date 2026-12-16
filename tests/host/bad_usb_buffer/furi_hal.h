#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define FURI_HAL_BT_ADV_NAME_LENGTH 18
#define GAP_MAC_ADDR_SIZE           6
#define HID_MANUF_PRODUCT_NAME_LEN  32
#define HID_KB_MAX_KEYS             6
#define HID_KB_LED_NUM              (1 << 0)

#define HID_KEYBOARD_NONE           0x00
#define HID_KEYBOARD_A              0x04
#define HID_KEYBOARD_B              0x05
#define HID_KEYBOARD_C              0x06
#define HID_KEYBOARD_D              0x07
#define HID_KEYBOARD_E              0x08
#define HID_KEYBOARD_F              0x09
#define HID_KEYBOARD_G              0x0A
#define HID_KEYBOARD_H              0x0B
#define HID_KEYBOARD_I              0x0C
#define HID_KEYBOARD_J              0x0D
#define HID_KEYBOARD_K              0x0E
#define HID_KEYBOARD_L              0x0F
#define HID_KEYBOARD_M              0x10
#define HID_KEYBOARD_N              0x11
#define HID_KEYBOARD_O              0x12
#define HID_KEYBOARD_P              0x13
#define HID_KEYBOARD_Q              0x14
#define HID_KEYBOARD_R              0x15
#define HID_KEYBOARD_S              0x16
#define HID_KEYBOARD_T              0x17
#define HID_KEYBOARD_U              0x18
#define HID_KEYBOARD_V              0x19
#define HID_KEYBOARD_W              0x1A
#define HID_KEYBOARD_X              0x1B
#define HID_KEYBOARD_Y              0x1C
#define HID_KEYBOARD_Z              0x1D
#define HID_KEYBOARD_1              0x1E
#define HID_KEYBOARD_2              0x1F
#define HID_KEYBOARD_3              0x20
#define HID_KEYBOARD_4              0x21
#define HID_KEYBOARD_5              0x22
#define HID_KEYBOARD_6              0x23
#define HID_KEYBOARD_7              0x24
#define HID_KEYBOARD_8              0x25
#define HID_KEYBOARD_9              0x26
#define HID_KEYBOARD_0              0x27
#define HID_KEYBOARD_RETURN         0x28
#define HID_KEYBOARD_ESCAPE         0x29
#define HID_KEYBOARD_DELETE         0x2A
#define HID_KEYBOARD_TAB            0x2B
#define HID_KEYBOARD_SPACEBAR       0x2C
#define HID_KEYBOARD_MINUS          0x2D
#define HID_KEYBOARD_SEMICOLON      0x33
#define HID_KEYBOARD_DOT            0x37
#define HID_KEYBOARD_CAPS_LOCK      0x39
#define HID_KEYBOARD_F1             0x3A
#define HID_KEYBOARD_F2             0x3B
#define HID_KEYBOARD_F3             0x3C
#define HID_KEYBOARD_F4             0x3D
#define HID_KEYBOARD_F5             0x3E
#define HID_KEYBOARD_F6             0x3F
#define HID_KEYBOARD_F7             0x40
#define HID_KEYBOARD_F8             0x41
#define HID_KEYBOARD_F9             0x42
#define HID_KEYBOARD_F10            0x43
#define HID_KEYBOARD_F11            0x44
#define HID_KEYBOARD_F12            0x45
#define HID_KEYBOARD_PRINT_SCREEN   0x46
#define HID_KEYBOARD_SCROLL_LOCK    0x47
#define HID_KEYBOARD_PAUSE          0x48
#define HID_KEYBOARD_INSERT         0x49
#define HID_KEYBOARD_HOME           0x4A
#define HID_KEYBOARD_PAGE_UP        0x4B
#define HID_KEYBOARD_DELETE_FORWARD 0x4C
#define HID_KEYBOARD_END            0x4D
#define HID_KEYBOARD_PAGE_DOWN      0x4E
#define HID_KEYBOARD_RIGHT_ARROW    0x4F
#define HID_KEYBOARD_LEFT_ARROW     0x50
#define HID_KEYBOARD_DOWN_ARROW     0x51
#define HID_KEYBOARD_UP_ARROW       0x52
#define HID_KEYPAD_NUMLOCK          0x53
#define HID_KEYPAD_1                0x59
#define HID_KEYPAD_2                0x5A
#define HID_KEYPAD_3                0x5B
#define HID_KEYPAD_4                0x5C
#define HID_KEYPAD_5                0x5D
#define HID_KEYPAD_6                0x5E
#define HID_KEYPAD_7                0x5F
#define HID_KEYPAD_8                0x60
#define HID_KEYPAD_9                0x61
#define HID_KEYPAD_0                0x62
#define HID_KEYBOARD_APPLICATION    0x65
#define HID_KEYBOARD_F13            0x68
#define HID_KEYBOARD_F14            0x69
#define HID_KEYBOARD_F15            0x6A
#define HID_KEYBOARD_F16            0x6B
#define HID_KEYBOARD_F17            0x6C
#define HID_KEYBOARD_F18            0x6D
#define HID_KEYBOARD_F19            0x6E
#define HID_KEYBOARD_F20            0x6F
#define HID_KEYBOARD_F21            0x70
#define HID_KEYBOARD_F22            0x71
#define HID_KEYBOARD_F23            0x72
#define HID_KEYBOARD_F24            0x73
#define HID_KEYBOARD_LOCK_NUM_LOCK  0x83

#define HID_MOUSE_BTN_LEFT  (1 << 0)
#define HID_MOUSE_BTN_RIGHT (1 << 1)
#define HID_MOUSE_BTN_WHEEL (1 << 2)

#define HID_CONSUMER_UNASSIGNED           0x0000
#define HID_CONSUMER_POWER                0x0030
#define HID_CONSUMER_RESET                0x0031
#define HID_CONSUMER_SLEEP                0x0032
#define HID_CONSUMER_SNAPSHOT             0x0065
#define HID_CONSUMER_BRIGHTNESS_INCREMENT 0x006F
#define HID_CONSUMER_BRIGHTNESS_DECREMENT 0x0070
#define HID_CONSUMER_PLAY                 0x00B0
#define HID_CONSUMER_PAUSE                0x00B1
#define HID_CONSUMER_SCAN_NEXT_TRACK      0x00B5
#define HID_CONSUMER_SCAN_PREVIOUS_TRACK  0x00B6
#define HID_CONSUMER_STOP                 0x00B7
#define HID_CONSUMER_EJECT                0x00B8
#define HID_CONSUMER_PLAY_PAUSE           0x00CD
#define HID_CONSUMER_MUTE                 0x00E2
#define HID_CONSUMER_VOLUME_INCREMENT     0x00E9
#define HID_CONSUMER_VOLUME_DECREMENT     0x00EA
#define HID_CONSUMER_AL_LOGOFF            0x019C
#define HID_CONSUMER_AC_HOME              0x0223
#define HID_CONSUMER_AC_BACK              0x0224
#define HID_CONSUMER_AC_FORWARD           0x0225
#define HID_CONSUMER_AC_REFRESH           0x0227
#define HID_CONSUMER_AC_EXIT              0x0204
#define HID_CONSUMER_FN_GLOBE             0x029D

enum HidKeyboardMods {
    KEY_MOD_LEFT_CTRL = (1 << 8),
    KEY_MOD_LEFT_SHIFT = (1 << 9),
    KEY_MOD_LEFT_ALT = (1 << 10),
    KEY_MOD_LEFT_GUI = (1 << 11),
    KEY_MOD_RIGHT_CTRL = (1 << 12),
    KEY_MOD_RIGHT_SHIFT = (1 << 13),
    KEY_MOD_RIGHT_ALT = (1 << 14),
    KEY_MOD_RIGHT_GUI = (1 << 15),
};

typedef void (*HidStateCallback)(bool state, void* context);

typedef struct {
    uint32_t vid;
    uint32_t pid;
    char manuf[HID_MANUF_PRODUCT_NAME_LEN];
    char product[HID_MANUF_PRODUCT_NAME_LEN];
} FuriHalUsbHidConfig;

extern const uint16_t hid_asciimap[128];

typedef struct FuriThread FuriThread;
typedef void* FuriThreadId;
typedef int32_t (*FuriThreadCallback)(void* context);

#define FuriFlagWaitAny       (0x00000000U)
#define FuriFlagNoClear       (0x00000002U)
#define FuriFlagError         (0x80000000U)
#define FuriFlagErrorTimeout  (0xFFFFFFFEU)
#define FuriFlagErrorResource (0xFFFFFFFDU)
#define FuriWaitForever       (0xFFFFFFFFU)

static inline uint32_t furi_get_tick(void) {
    return 0;
}
static inline void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}
static inline void furi_record_close(const char* name) {
    (void)name;
}
static inline FuriThread* furi_thread_alloc_ex(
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
static inline void furi_thread_start(FuriThread* thread) {
    (void)thread;
}
static inline bool furi_thread_join(FuriThread* thread) {
    (void)thread;
    return true;
}
static inline void furi_thread_free(FuriThread* thread) {
    (void)thread;
}
static inline FuriThreadId furi_thread_get_id(FuriThread* thread) {
    (void)thread;
    return NULL;
}
static inline uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    (void)thread_id;
    return flags;
}
static inline uint32_t furi_thread_flags_get(void) {
    return 0;
}
static inline uint32_t furi_thread_flags_clear(uint32_t flags) {
    return flags;
}
static inline uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    (void)flags;
    (void)options;
    (void)timeout;
    return 0;
}

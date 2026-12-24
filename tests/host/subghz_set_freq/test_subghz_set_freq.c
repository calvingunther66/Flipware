#include "subghz_i.h"
#include <furi_hal_subghz.h>
#include <applications/main/subghz/scenes/subghz_scene_start.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Minimal stubs for Submenu, VariableItemList, NumberInput, Popup, SubGhzSetting
// ---------------------------------------------------------------------------

#define MAX_SUBMENU_ITEMS 128
#define MAX_VAR_ITEMS     8
#define MAX_FREQS         32
#define MAX_PRESETS       16

struct Submenu {
    char labels[MAX_SUBMENU_ITEMS][64];
    uint32_t indices[MAX_SUBMENU_ITEMS];
    size_t count;
    uint32_t selected;
};

struct VariableItem {
    char label[32];
    char value_text[32];
    uint8_t values_count;
    uint8_t current_index;
    VariableItemChangeCallback change_cb;
    void* context;
};

struct VariableItemList {
    struct VariableItem items[MAX_VAR_ITEMS];
    size_t count;
    uint8_t selected;
    VariableItemListEnterCallback enter_cb;
    void* enter_context;
};

struct NumberInput {
    char header[64];
    NumberInputCallback cb;
    void* context;
    int32_t current;
    int32_t min_val;
    int32_t max_val;
};

struct Popup {
    char header[64];
    char text[128];
    PopupCallback cb;
    void* context;
    uint32_t timeout;
    bool timeout_enabled;
};

struct ViewDispatcher {
    uint32_t current_view;
    uint32_t last_custom_event;
    size_t custom_event_count;
};

struct SceneManager {
    uint32_t states[SubGhzSceneNum];
    uint32_t last_next_scene;
    size_t next_scene_count;
};

struct SubGhzSetting {
    uint32_t freqs[MAX_FREQS];
    size_t freq_count;
    uint32_t default_freq_idx;
    const char* preset_names[MAX_PRESETS];
    uint8_t preset_data[MAX_PRESETS][8];
    size_t preset_data_size[MAX_PRESETS];
    size_t preset_count;
};

struct SubGhzTxRx {
    SubGhzSetting* setting;
};

static char g_last_gen_mod[32] = {0};
static uint32_t g_last_gen_freq = 0;
static char g_last_gen_proto[32] = {0};
static size_t g_gen_call_count = 0;

bool furi_hal_subghz_is_frequency_valid(uint32_t value) {
    return (value >= 281000000 && value <= 361000000) ||
           (value >= 378000000 && value <= 481000000) ||
           (value >= 749000000 && value <= 962000000);
}

void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event) {
    vd->last_custom_event = event;
    vd->custom_event_count++;
}

void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id) {
    vd->current_view = view_id;
}

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id) {
    return sm->states[scene_id];
}

void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state) {
    sm->states[scene_id] = state;
}

void scene_manager_next_scene(SceneManager* sm, uint32_t next_scene) {
    sm->last_next_scene = next_scene;
    sm->next_scene_count++;
}

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* context) {
    (void)callback;
    (void)context;
    assert(submenu->count < MAX_SUBMENU_ITEMS);
    snprintf(submenu->labels[submenu->count], sizeof(submenu->labels[0]), "%s", label);
    submenu->indices[submenu->count] = index;
    submenu->count++;
}

void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
    submenu->selected = index;
}

void submenu_reset(Submenu* submenu) {
    submenu->count = 0;
}

VariableItemList* subghz_get_variable_item_list(SubGhz* subghz) {
    if(!subghz->variable_item_list) {
        subghz->variable_item_list = calloc(1, sizeof(VariableItemList));
    }
    return subghz->variable_item_list;
}

NumberInput* subghz_get_number_input(SubGhz* subghz) {
    if(!subghz->number_input) {
        subghz->number_input = calloc(1, sizeof(NumberInput));
    }
    return subghz->number_input;
}

Popup* subghz_get_popup(SubGhz* subghz) {
    if(!subghz->popup) {
        subghz->popup = calloc(1, sizeof(Popup));
    }
    return subghz->popup;
}

void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id) {
    if(view_id == SubGhzViewIdVariableItemList && subghz->variable_item_list) {
        free(subghz->variable_item_list);
        subghz->variable_item_list = NULL;
    } else if(view_id == SubGhzViewIdNumberInput && subghz->number_input) {
        free(subghz->number_input);
        subghz->number_input = NULL;
    } else if(view_id == SubGhzViewIdPopup && subghz->popup) {
        free(subghz->popup);
        subghz->popup = NULL;
    }
}

void subghz_file_name_clear(SubGhz* subghz) {
    (void)subghz;
}

VariableItem* variable_item_list_add(
    VariableItemList* list,
    const char* label,
    uint8_t values_count,
    VariableItemChangeCallback change_cb,
    void* context) {
    assert(list->count < MAX_VAR_ITEMS);
    VariableItem* item = &list->items[list->count++];
    memset(item, 0, sizeof(*item));
    snprintf(item->label, sizeof(item->label), "%s", label);
    item->values_count = values_count;
    item->change_cb = change_cb;
    item->context = context;
    return item;
}

VariableItem* variable_item_list_get(VariableItemList* list, uint8_t position) {
    assert(position < list->count);
    return &list->items[position];
}

void variable_item_list_set_enter_callback(
    VariableItemList* list,
    VariableItemListEnterCallback cb,
    void* context) {
    list->enter_cb = cb;
    list->enter_context = context;
}

void variable_item_list_set_selected_item(VariableItemList* list, uint8_t index) {
    list->selected = index;
}

void variable_item_list_reset(VariableItemList* list) {
    list->count = 0;
}

void* variable_item_get_context(VariableItem* item) {
    return item->context;
}

uint8_t variable_item_get_current_value_index(VariableItem* item) {
    return item->current_index;
}

void variable_item_set_current_value_index(VariableItem* item, uint8_t index) {
    item->current_index = index;
}

void variable_item_set_current_value_text(VariableItem* item, const char* text) {
    snprintf(item->value_text, sizeof(item->value_text), "%s", text);
}

void number_input_set_header_text(NumberInput* ni, const char* text) {
    snprintf(ni->header, sizeof(ni->header), "%s", text);
}

void number_input_set_result_callback(
    NumberInput* ni,
    NumberInputCallback input_cb,
    void* context,
    int32_t current_number,
    int32_t min_value,
    int32_t max_value) {
    ni->cb = input_cb;
    ni->context = context;
    ni->current = current_number;
    ni->min_val = min_value;
    ni->max_val = max_value;
}

void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    snprintf(popup->header, sizeof(popup->header), "%s", text);
}

void popup_set_text(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    snprintf(popup->text, sizeof(popup->text), "%s", text);
}

void popup_set_callback(Popup* popup, PopupCallback callback) {
    popup->cb = callback;
}

void popup_set_context(Popup* popup, void* context) {
    popup->context = context;
}

void popup_set_timeout(Popup* popup, uint32_t timeout_in_ms) {
    popup->timeout = timeout_in_ms;
}

void popup_enable_timeout(Popup* popup) {
    popup->timeout_enabled = true;
}

void popup_disable_timeout(Popup* popup) {
    popup->timeout_enabled = false;
}

void popup_reset(Popup* popup) {
    memset(popup, 0, sizeof(*popup));
}

SubGhzSetting* subghz_txrx_get_setting(SubGhzTxRx* instance) {
    return instance->setting;
}

size_t subghz_setting_get_frequency_count(SubGhzSetting* instance) {
    return instance->freq_count;
}

uint32_t subghz_setting_get_frequency(SubGhzSetting* instance, size_t idx) {
    return idx < instance->freq_count ? instance->freqs[idx] : 0;
}

uint32_t subghz_setting_get_frequency_default_index(SubGhzSetting* instance) {
    return instance->default_freq_idx;
}

size_t subghz_setting_get_preset_count(SubGhzSetting* instance) {
    return instance->preset_count;
}

const char* subghz_setting_get_preset_name(SubGhzSetting* instance, size_t idx) {
    return idx < instance->preset_count ? instance->preset_names[idx] : instance->preset_names[0];
}

uint8_t* subghz_setting_get_preset_data(SubGhzSetting* instance, size_t idx) {
    return idx < instance->preset_count ? instance->preset_data[idx] : NULL;
}

size_t subghz_setting_get_preset_data_size(SubGhzSetting* instance, size_t idx) {
    return idx < instance->preset_count ? instance->preset_data_size[idx] : 0;
}

// Stubs for protocol generation helpers referenced by subghz_scene_set_type.c and subghz_gen_info.c
static bool record_gen(const char* mod, uint32_t freq, const char* proto) {
    snprintf(g_last_gen_mod, sizeof(g_last_gen_mod), "%s", mod ? mod : "");
    g_last_gen_freq = freq;
    snprintf(g_last_gen_proto, sizeof(g_last_gen_proto), "%s", proto ? proto : "");
    g_gen_call_count++;
    return true;
}

void subghz_txrx_gen_serial_gangqi(uint64_t* result_key) {
    *result_key = 0x12345678ULL;
}

void subghz_txrx_gen_key_marantec(uint64_t* result_key) {
    *result_key = 0x87654321ULL;
}

bool subghz_txrx_gen_data_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    const char* protocol_name,
    uint64_t key,
    uint32_t bit) {
    (void)context;
    (void)key;
    (void)bit;
    return record_gen(preset_name, frequency, protocol_name);
}

bool subghz_txrx_gen_data_protocol_and_te(
    SubGhzTxRx* instance,
    const char* preset_name,
    uint32_t frequency,
    const char* protocol_name,
    uint64_t key,
    uint32_t bit,
    uint32_t te) {
    (void)instance;
    (void)key;
    (void)bit;
    (void)te;
    return record_gen(preset_name, frequency, protocol_name);
}

bool subghz_txrx_gen_keeloq_protocol(
    SubGhzTxRx* instance,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    const char* manufacture_name) {
    (void)instance;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, manufacture_name);
}

bool subghz_txrx_gen_keeloq_seed_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    uint32_t seed,
    const char* manufacture_name) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    (void)seed;
    return record_gen(preset_name, frequency, manufacture_name);
}

bool subghz_txrx_gen_nice_flor_s_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    bool nice_one) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    (void)nice_one;
    return record_gen(preset_name, frequency, "Nice Flor-S");
}

bool subghz_txrx_gen_faac_slh_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint32_t cnt,
    uint32_t seed,
    const char* manufacture_name) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    (void)seed;
    return record_gen(preset_name, frequency, manufacture_name);
}

bool subghz_txrx_gen_alutech_at_4n_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "Alutech_at_4n");
}

bool subghz_txrx_gen_somfy_telis_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "Somfy_Telis");
}

bool subghz_txrx_gen_somfy_keytis_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "Somfy_Keytis");
}

bool subghz_txrx_gen_kinggates_stylo_4k_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "KingGates_stylo_4k");
}

bool subghz_txrx_gen_beninca_arc_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint32_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "Beninca_ARC");
}

bool subghz_txrx_gen_jarolift_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "Jarolift");
}

bool subghz_txrx_gen_ditec_gol4_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(preset_name, frequency, "Ditec_GOL4");
}

bool subghz_txrx_gen_came_atomo_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)cnt;
    return record_gen(preset_name, frequency, "CAME_Atomo");
}

bool subghz_txrx_gen_phoenix_v2_protocol(
    void* context,
    const char* preset_name,
    uint32_t frequency,
    uint32_t serial,
    uint16_t cnt) {
    (void)context;
    (void)serial;
    (void)cnt;
    return record_gen(preset_name, frequency, "Phoenix_V2");
}

bool subghz_txrx_gen_secplus_v2_protocol(
    SubGhzTxRx* instance,
    const char* name_preset,
    uint32_t frequency,
    uint32_t serial,
    uint8_t btn,
    uint32_t cnt) {
    (void)instance;
    (void)serial;
    (void)btn;
    (void)cnt;
    return record_gen(name_preset, frequency, "SecPlus_v2");
}

bool subghz_txrx_gen_secplus_v1_protocol(
    SubGhzTxRx* instance,
    const char* name_preset,
    uint32_t frequency) {
    (void)instance;
    return record_gen(name_preset, frequency, "SecPlus_v1");
}

// ---------------------------------------------------------------------------
// Test fixture
// ---------------------------------------------------------------------------

typedef struct {
    SubGhz subghz;
    SubGhzTxRx txrx;
    SubGhzSetting setting;
    SceneManager sm;
    ViewDispatcher vd;
    Submenu submenu;
    GenInfo gen_info;
} TestFixture;

static void fixture_init(TestFixture* f) {
    memset(f, 0, sizeof(*f));
    static const uint32_t freqs[] = {
        300000000,
        315000000,
        390000000,
        430500000,
        433420000,
        433920000,
        434420000,
        434775000, // custom/user frequency with 3 decimals
        868350000,
        868800000,
    };
    f->setting.freq_count = sizeof(freqs) / sizeof(freqs[0]);
    for(size_t i = 0; i < f->setting.freq_count; i++) {
        f->setting.freqs[i] = freqs[i];
    }
    f->setting.default_freq_idx = 5; // 433.92 MHz

    static const char* presets[] = {
        "AM270",
        "AM650",
        "FM238",
        "FM476",
        "FM12K",
        "UserCustom",
    };
    f->setting.preset_count = sizeof(presets) / sizeof(presets[0]);
    for(size_t i = 0; i < f->setting.preset_count; i++) {
        f->setting.preset_names[i] = presets[i];
        f->setting.preset_data[i][0] = (uint8_t)(0xA0 + i);
        f->setting.preset_data_size[i] = 4;
    }

    f->txrx.setting = &f->setting;
    f->subghz.txrx = &f->txrx;
    f->subghz.scene_manager = &f->sm;
    f->subghz.view_dispatcher = &f->vd;
    f->subghz.submenu = &f->submenu;
    f->subghz.gen_info = &f->gen_info;
    f->subghz.error_str = furi_string_alloc();

    g_gen_call_count = 0;
    g_last_gen_freq = 0;
    g_last_gen_mod[0] = '\0';
    g_last_gen_proto[0] = '\0';
}

static void fixture_deinit(TestFixture* f) {
    subghz_release_lazy_view(&f->subghz, SubGhzViewIdVariableItemList);
    subghz_release_lazy_view(&f->subghz, SubGhzViewIdNumberInput);
    subghz_release_lazy_view(&f->subghz, SubGhzViewIdPopup);
    furi_string_free(f->subghz.error_str);
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

static void test_deduplicated_protocol_list_and_defaults(void) {
    TestFixture f;
    fixture_init(&f);

    subghz_scene_set_type_on_enter(&f.subghz);
    assert(f.submenu.count == SetTypeMAX);
    assert(SetTypeMAX == 77);

    // Verify all labels are non-empty and unique
    for(size_t i = 0; i < f.submenu.count; i++) {
        assert(strlen(f.submenu.labels[i]) > 0);
        for(size_t j = i + 1; j < f.submenu.count; j++) {
            assert(strcmp(f.submenu.labels[i], f.submenu.labels[j]) != 0);
        }
    }

    // Verify every SetType fills valid default freq & mod
    for(SetType t = 0; t < SetTypeMAX; t++) {
        GenInfo info;
        subghz_gen_info_reset(&info);
        subghz_scene_set_type_fill_generation_infos(&info, t);
        assert(furi_hal_subghz_is_frequency_valid(info.freq));
        assert(info.mod != NULL);
        assert(strlen(info.mod) > 0);
    }

    // Verify preserved distinctions
    GenInfo came12, came24, zkteco, sommer_fm476, sommer_fm12k;
    subghz_scene_set_type_fill_generation_infos(&came12, SetTypeCAME12bit);
    subghz_scene_set_type_fill_generation_infos(&came24, SetTypeCAME24bit);
    assert(came12.data.bits == 12 && came24.data.bits == 24);

    subghz_scene_set_type_fill_generation_infos(&zkteco, SetTypeZKTeco430);
    assert(zkteco.freq == 430500000 && zkteco.data.te == 357);

    subghz_scene_set_type_fill_generation_infos(&sommer_fm476, SetTypeSommer_FM);
    subghz_scene_set_type_fill_generation_infos(&sommer_fm12k, SetTypeSommer_FM12K);
    assert(strcmp(sommer_fm476.mod, "FM476") == 0);
    assert(strcmp(sommer_fm12k.mod, "FM12K") == 0);

    subghz_scene_set_type_on_exit(&f.subghz);
    fixture_deinit(&f);
    printf("PASS test_deduplicated_protocol_list_and_defaults\n");
}

static void test_set_freq_defaults_pickers_and_basic_flow(void) {
    TestFixture f;
    fixture_init(&f);

    scene_manager_set_scene_state(&f.sm, SubGhzSceneSetType, SubmenuIndexAddManually);
    subghz_scene_set_type_on_enter(&f.subghz);

    // Select Princeton in SetType -> transitions to SetFreq
    SceneManagerEvent ev = {.type = SceneManagerEventTypeCustom, .event = SetTypePrinceton};
    assert(subghz_scene_set_type_on_event(&f.subghz, ev) == true);
    assert(f.sm.last_next_scene == SubGhzSceneSetFreq);
    subghz_scene_set_type_on_exit(&f.subghz);

    // Enter SetFreq -> defaults pre-selected (433.92, AM650)
    subghz_scene_set_freq_on_enter(&f.subghz);
    assert(f.vd.current_view == SubGhzViewIdVariableItemList);
    assert(f.subghz.variable_item_list->count == 3);
    assert(strcmp(f.subghz.variable_item_list->items[0].label, "Frequency") == 0);
    assert(strcmp(f.subghz.variable_item_list->items[0].value_text, "433.92") == 0);
    assert(strcmp(f.subghz.variable_item_list->items[1].label, "Modulation") == 0);
    assert(strcmp(f.subghz.variable_item_list->items[1].value_text, "AM650") == 0);
    assert(strcmp(f.subghz.variable_item_list->items[2].label, "Continue") == 0);

    // Scroll Frequency to 315.00 MHz (index 1)
    VariableItem* freq_item = variable_item_list_get(f.subghz.variable_item_list, 0);
    variable_item_set_current_value_index(freq_item, 1);
    freq_item->change_cb(freq_item);
    assert(f.gen_info.freq == 315000000);
    assert(strcmp(freq_item->value_text, "315.00") == 0);

    // Scroll Modulation to UserCustom (index 5)
    VariableItem* mod_item = variable_item_list_get(f.subghz.variable_item_list, 1);
    variable_item_set_current_value_index(mod_item, 5);
    mod_item->change_cb(mod_item);
    assert(strcmp(f.gen_info.mod, "UserCustom") == 0);
    assert(strcmp(mod_item->value_text, "UserCustom") == 0);

    // Press OK on Continue -> generates protocol with chosen freq & mod and enters SaveName
    f.subghz.variable_item_list->enter_cb(f.subghz.variable_item_list->enter_context, 2);
    assert(f.vd.last_custom_event == SubGhzCustomEventSceneSetFreqContinue);
    SceneManagerEvent cont_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventSceneSetFreqContinue};
    assert(subghz_scene_set_freq_on_event(&f.subghz, cont_ev) == true);
    assert(g_gen_call_count == 1);
    assert(g_last_gen_freq == 315000000);
    assert(strcmp(g_last_gen_mod, "UserCustom") == 0);
    assert(f.sm.last_next_scene == SubGhzSceneSaveName);

    subghz_scene_set_freq_on_exit(&f.subghz);
    assert(f.subghz.variable_item_list == NULL);
    assert(f.subghz.number_input == NULL);
    assert(f.subghz.popup == NULL);

    fixture_deinit(&f);
    printf("PASS test_set_freq_defaults_pickers_and_basic_flow\n");
}

static void test_custom_khz_input_error_retry_and_back_cleanup(void) {
    TestFixture f;
    fixture_init(&f);

    scene_manager_set_scene_state(&f.sm, SubGhzSceneSetType, SubmenuIndexAddManuallyAdvanced);
    subghz_scene_set_type_on_enter(&f.subghz);
    SceneManagerEvent pick = {.type = SceneManagerEventTypeCustom, .event = SetTypeDoorHan};
    assert(subghz_scene_set_type_on_event(&f.subghz, pick) == true);
    subghz_scene_set_type_on_exit(&f.subghz);

    subghz_scene_set_freq_on_enter(&f.subghz);

    // Press OK on Frequency -> opens NumberInput pre-filled with 433920 kHz
    f.subghz.variable_item_list->enter_cb(f.subghz.variable_item_list->enter_context, 0);
    assert(f.vd.last_custom_event == SubGhzCustomEventSceneSettingFrequency);
    SceneManagerEvent open_ni = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventSceneSettingFrequency};
    assert(subghz_scene_set_freq_on_event(&f.subghz, open_ni) == true);
    assert(f.vd.current_view == SubGhzViewIdNumberInput);
    assert(f.subghz.number_input != NULL);
    assert(f.subghz.number_input->current == 433920);

    // Enter out-of-range frequency (500000 kHz = 500 MHz) -> Popup error
    f.subghz.number_input->cb(f.subghz.number_input->context, 500000);
    assert(f.vd.last_custom_event == SubGhzCustomEventNumberInputError);
    SceneManagerEvent err_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventNumberInputError};
    assert(subghz_scene_set_freq_on_event(&f.subghz, err_ev) == true);
    assert(f.vd.current_view == SubGhzViewIdPopup);
    assert(f.subghz.popup != NULL);
    assert(f.gen_info.freq == 433920000); // unchanged

    // Popup timeout -> returns to NumberInput for retry
    f.subghz.popup->cb(f.subghz.popup->context);
    assert(f.vd.last_custom_event == SubGhzCustomEventNumberInputRetry);
    SceneManagerEvent retry_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventNumberInputRetry};
    assert(subghz_scene_set_freq_on_event(&f.subghz, retry_ev) == true);
    assert(f.vd.current_view == SubGhzViewIdNumberInput);

    // Enter valid custom kHz frequency (433425 kHz = 433.425 MHz)
    f.subghz.number_input->cb(f.subghz.number_input->context, 433425);
    assert(f.vd.last_custom_event == SubGhzCustomEventNumberInputDone);
    SceneManagerEvent done_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventNumberInputDone};
    assert(subghz_scene_set_freq_on_event(&f.subghz, done_ev) == true);
    assert(f.vd.current_view == SubGhzViewIdVariableItemList);
    assert(f.gen_info.freq == 433425000);
    assert(strcmp(f.subghz.variable_item_list->items[0].value_text, "433.425") == 0);

    // Advanced mode Continue for DoorHan (GenKeeloq) -> routes to SubGhzSceneSetSerial
    SceneManagerEvent cont_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventSceneSetFreqContinue};
    assert(subghz_scene_set_freq_on_event(&f.subghz, cont_ev) == true);
    assert(f.sm.last_next_scene == SubGhzSceneSetSerial);
    assert(f.gen_info.freq == 433425000);

    // Back from VariableItemList is not consumed (returns to SetType) and on_exit releases all lazy views
    SceneManagerEvent back_ev = {.type = SceneManagerEventTypeBack, .event = 0};
    assert(subghz_scene_set_freq_on_event(&f.subghz, back_ev) == false);
    subghz_scene_set_freq_on_exit(&f.subghz);
    assert(f.subghz.variable_item_list == NULL);
    assert(f.subghz.number_input == NULL);
    assert(f.subghz.popup == NULL);

    // Re-entering SetType restores previously selected DoorHan item
    subghz_scene_set_type_on_enter(&f.subghz);
    assert(f.submenu.selected == SetTypeDoorHan);
    subghz_scene_set_type_on_exit(&f.subghz);

    fixture_deinit(&f);
    printf("PASS test_custom_khz_input_error_retry_and_back_cleanup\n");
}

static void test_advanced_routing_for_data_and_secplus1(void) {
    TestFixture f;
    fixture_init(&f);

    scene_manager_set_scene_state(&f.sm, SubGhzSceneSetType, SubmenuIndexAddManuallyAdvanced);

    // GenData -> SubGhzSceneSetKey
    subghz_gen_info_reset(&f.gen_info);
    subghz_scene_set_type_fill_generation_infos(&f.gen_info, SetTypeCAME12bit);
    subghz_scene_set_freq_on_enter(&f.subghz);
    SceneManagerEvent cont_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventSceneSetFreqContinue};
    assert(subghz_scene_set_freq_on_event(&f.subghz, cont_ev) == true);
    assert(f.sm.last_next_scene == SubGhzSceneSetKey);
    subghz_scene_set_freq_on_exit(&f.subghz);

    // GenSecPlus1 -> generates immediately and goes to SubGhzSceneSaveName
    subghz_gen_info_reset(&f.gen_info);
    subghz_scene_set_type_fill_generation_infos(&f.gen_info, SetTypeSecPlus_v1);
    subghz_scene_set_freq_on_enter(&f.subghz);
    assert(strcmp(f.subghz.variable_item_list->items[0].value_text, "315.00") == 0);
    assert(subghz_scene_set_freq_on_event(&f.subghz, cont_ev) == true);
    assert(g_gen_call_count == 1);
    assert(g_last_gen_freq == 315000000);
    assert(f.sm.last_next_scene == SubGhzSceneSaveName);
    subghz_scene_set_freq_on_exit(&f.subghz);

    fixture_deinit(&f);
    printf("PASS test_advanced_routing_for_data_and_secplus1\n");
}

int main(void) {
    test_deduplicated_protocol_list_and_defaults();
    test_set_freq_defaults_pickers_and_basic_flow();
    test_custom_khz_input_error_retry_and_back_cleanup();
    test_advanced_routing_for_data_and_secplus1();
    printf("ALL subghz_set_freq tests passed!\n");
    return 0;
}

#include <furi.h>
#include <ibutton/ibutton_key.h>
#include <ibutton/ibutton_protocols.h>
#include <one_wire/maxim_crc.h>
#include <storage/storage.h>
#include <string.h>

#include "../test.h" // IWYU pragma: keep

#define IBUTTON_TEST_TMP_DIR EXT_PATH(".tmp/unit_tests")

typedef struct {
    const char* name;
    uint8_t family_code;
    bool has_ext_data;
    const char* mem_brief_suffix;
    bool generic_behavior;
} DallasProtocolCase;

static const DallasProtocolCase dallas_cases[] = {
    {
        .name = "DS1990",
        .family_code = 0x01U,
        .has_ext_data = false,
        .mem_brief_suffix = NULL,
        .generic_behavior = false,
    },
    {
        .name = "DS1420",
        .family_code = 0x81U,
        .has_ext_data = false,
        .mem_brief_suffix = NULL,
        .generic_behavior = false,
    },
    {
        .name = "(non-specific)",
        .family_code = 0x00U,
        .has_ext_data = false,
        .mem_brief_suffix = NULL,
        .generic_behavior = true,
    },
    {
        .name = "DS1992",
        .family_code = 0x08U,
        .has_ext_data = true,
        .mem_brief_suffix = "SRAM: 1 Kbit\n",
        .generic_behavior = false,
    },
    {
        .name = "DS1996",
        .family_code = 0x0CU,
        .has_ext_data = true,
        .mem_brief_suffix = "SRAM: 64 Kbit\n",
        .generic_behavior = false,
    },
    {
        .name = "DS1971",
        .family_code = 0x14U,
        .has_ext_data = true,
        .mem_brief_suffix = "EEPROM: 256 bit\n",
        .generic_behavior = false,
    },
};

static void test_dallas_fill_rom(
    iButtonProtocols* protocols,
    iButtonKey* key,
    uint8_t family_code,
    const uint8_t serial[6]) {
    iButtonEditableData editable = {0};
    ibutton_protocols_get_editable_data(protocols, key, &editable);
    mu_assert_int_eq(8, editable.size);
    editable.ptr[0] = family_code;
    memcpy(&editable.ptr[1], serial, 6);
    editable.ptr[7] = maxim_crc8(editable.ptr, 7, MAXIM_CRC8_INIT);
}

MU_TEST(test_ibutton_dallas_save_load_render_validate_edit) {
    iButtonProtocols* protocols = ibutton_protocols_alloc();
    const size_t max_data_size = ibutton_protocols_get_max_data_size(protocols);
    iButtonKey* key = ibutton_key_alloc(max_data_size);
    iButtonKey* loaded = ibutton_key_alloc(max_data_size);
    FuriString* rendered = furi_string_alloc();
    FuriString* expected = furi_string_alloc();
    FuriString* path = furi_string_alloc();
    Storage* storage = furi_record_open(RECORD_STORAGE);

    const uint8_t serial[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

    for(size_t i = 0; i < COUNT_OF(dallas_cases); ++i) {
        const DallasProtocolCase* tc = &dallas_cases[i];
        const iButtonProtocolId id = ibutton_protocols_get_id_by_name(protocols, tc->name);
        mu_check(id != iButtonProtocolIdInvalid);

        ibutton_key_reset(key);
        ibutton_key_set_protocol_id(key, id);

        const uint8_t rom_family = tc->generic_behavior ? 0x5AU : tc->family_code;
        test_dallas_fill_rom(protocols, key, rom_family, serial);

        iButtonEditableData editable = {0};
        ibutton_protocols_get_editable_data(protocols, key, &editable);
        mu_assert_int_eq(8, editable.size);

        // Valid CRC check & render_error when valid
        mu_check(ibutton_protocols_is_valid(protocols, key));
        furi_string_reset(rendered);
        ibutton_protocols_render_error(protocols, key, rendered);
        mu_assert_string_eq("", furi_string_get_cstr(rendered));

        // render_uid
        furi_string_reset(rendered);
        ibutton_protocols_render_uid(protocols, key, rendered);
        furi_string_printf(
            expected,
            "ID: %02X %02X %02X %02X %02X %02X %02X %02X ",
            editable.ptr[0],
            editable.ptr[1],
            editable.ptr[2],
            editable.ptr[3],
            editable.ptr[4],
            editable.ptr[5],
            editable.ptr[6],
            editable.ptr[7]);
        mu_assert_string_eq(furi_string_get_cstr(expected), furi_string_get_cstr(rendered));

        // render_brief_data
        furi_string_reset(rendered);
        ibutton_protocols_render_brief_data(protocols, key, rendered);
        if(tc->generic_behavior) {
            mu_assert_string_eq(furi_string_get_cstr(expected), furi_string_get_cstr(rendered));
        } else {
            furi_string_cat_printf(expected, "\nFamily Code: %02X\n", editable.ptr[0]);
            if(tc->mem_brief_suffix != NULL) {
                furi_string_cat_str(expected, tc->mem_brief_suffix);
            }
            mu_assert_string_eq(furi_string_get_cstr(expected), furi_string_get_cstr(rendered));
        }

        // render_data for memory-backed protocols
        if(tc->has_ext_data) {
            furi_string_reset(rendered);
            ibutton_protocols_render_data(protocols, key, rendered);
            mu_check(
                furi_string_start_with_str(rendered, "\e#Memory Data\n--------------------\n"));
        }

        // Save and load round-trip
        furi_string_printf(path, "%s/dallas_test_%zu.ibtn", IBUTTON_TEST_TMP_DIR, i);
        storage_simply_remove(storage, furi_string_get_cstr(path));
        mu_check(ibutton_protocols_save(protocols, key, furi_string_get_cstr(path)));

        ibutton_key_reset(loaded);
        mu_check(ibutton_protocols_load(protocols, loaded, furi_string_get_cstr(path)));
        mu_assert_int_eq(id, ibutton_key_get_protocol_id(loaded));

        iButtonEditableData loaded_editable = {0};
        ibutton_protocols_get_editable_data(protocols, loaded, &loaded_editable);
        mu_assert_int_eq(8, loaded_editable.size);
        mu_assert_int_eq(0, memcmp(editable.ptr, loaded_editable.ptr, 8));
        storage_simply_remove(storage, furi_string_get_cstr(path));

        // Corrupt CRC and test is_valid / render_error / apply_edits
        const uint8_t valid_crc = editable.ptr[7];
        editable.ptr[0] = 0xAAU;
        editable.ptr[7] = (uint8_t)(valid_crc ^ 0xFFU);

        if(tc->generic_behavior) {
            mu_check(ibutton_protocols_is_valid(protocols, key));
            furi_string_reset(rendered);
            ibutton_protocols_render_error(protocols, key, rendered);
            mu_assert_string_eq("", furi_string_get_cstr(rendered));

            ibutton_protocols_apply_edits(protocols, key);
            mu_assert_int_eq(0xAAU, editable.ptr[0]);
            mu_assert_int_eq((uint8_t)(valid_crc ^ 0xFFU), editable.ptr[7]);
        } else {
            mu_check(!ibutton_protocols_is_valid(protocols, key));
            furi_string_reset(rendered);
            ibutton_protocols_render_error(protocols, key, rendered);
            mu_check(furi_string_start_with_str(rendered, "\e#CRC Error\e#\n"));

            ibutton_protocols_apply_edits(protocols, key);
            mu_assert_int_eq(tc->family_code, editable.ptr[0]);
            mu_assert_int_eq(valid_crc, editable.ptr[7]);
            mu_check(ibutton_protocols_is_valid(protocols, key));
        }
    }

    furi_record_close(RECORD_STORAGE);
    furi_string_free(path);
    furi_string_free(expected);
    furi_string_free(rendered);
    ibutton_key_free(loaded);
    ibutton_key_free(key);
    ibutton_protocols_free(protocols);
}

MU_TEST_SUITE(test_ibutton_dallas_suite) {
    MU_RUN_TEST(test_ibutton_dallas_save_load_render_validate_edit);
}

int run_minunit_test_ibutton(void) {
    MU_RUN_SUITE(test_ibutton_dallas_suite);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_ibutton)

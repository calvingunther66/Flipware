#include <update_util/resources/manifest.h>
#include <nfc/protocols/slix/slix_i.h>
#include <nfc/protocols/iso15693_3/iso15693_3_poller_i.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>
#include <nfc/protocols/texkom/texkom_i.h>
#include <targets/f7/furi_hal/furi_hal_nfc_i.h>
#include <FreeRTOS.h>
#include <FreeRTOS-Kernel/include/queue.h>
#include <task.h>

#include <rpc/rpc_i.h>
#include <flipper.pb.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <gui/view_i.h>

static constexpr auto unit_tests_api_table = sort(create_array_t<sym_entry>(
    API_METHOD(view_input, bool, (View*, InputEvent*)),
    API_METHOD(resource_manifest_reader_alloc, ResourceManifestReader*, (Storage*)),
    API_METHOD(resource_manifest_reader_free, void, (ResourceManifestReader*)),
    API_METHOD(resource_manifest_reader_open, bool, (ResourceManifestReader*, const char*)),
    API_METHOD(resource_manifest_reader_next, ResourceManifestEntry*, (ResourceManifestReader*)),
    API_METHOD(resource_manifest_reader_previous, ResourceManifestEntry*, (ResourceManifestReader*)),
    API_METHOD(slix_process_iso15693_3_error, SlixError, (Iso15693_3Error)),
    API_METHOD(iso15693_3_poller_get_data, const Iso15693_3Data*, (Iso15693_3Poller*)),
    API_METHOD(
        mf_classic_poller_search_dicts_for_nonce_key,
        MfClassicKey*,
        (MfClassicPollerDictAttackContext*, MfClassicNestedNonceArray*, KeysDict*, KeysDict*, bool)),
    API_METHOD(texkom_decode_intervals, bool, (TexkomData*, const uint8_t*, size_t)),
    API_METHOD(texkom_update_crc, void, (TexkomData*)),
    API_METHOD(texkom_make_blank, bool, (TexkomData*, TexkomType)),
    API_METHOD(furi_hal_nfc_iso14443a_listener_tx_timeout_ms, uint32_t, (size_t)),
    API_METHOD(rpc_system_storage_get_error, PB_CommandStatus, (FS_Error)),
    API_METHOD(xQueueSemaphoreTake, BaseType_t, (QueueHandle_t, TickType_t)),
    API_METHOD(
        xTaskGenericNotify,
        BaseType_t,
        (TaskHandle_t, UBaseType_t, uint32_t, eNotifyAction, uint32_t*)),
    API_METHOD(xTaskGetCurrentTaskHandle, TaskHandle_t, ()),
    API_METHOD(vQueueDelete, void, (QueueHandle_t)),
    API_METHOD(
        xQueueGenericCreateStatic,
        QueueHandle_t,
        (const UBaseType_t, const UBaseType_t, uint8_t*, StaticQueue_t*, const uint8_t)),
    API_METHOD(
        xQueueGenericSend,
        BaseType_t,
        (QueueHandle_t, const void* const, TickType_t, const BaseType_t)),
    API_VARIABLE(PB_Main_msg, PB_Main_msg_t),
    API_METHOD(subghz_custom_btn_remap, uint8_t, (const SubGhzCustomBtnMap*, size_t)),
    API_METHOD(
        subghz_custom_btn_remap_ext,
        uint8_t,
        (const SubGhzCustomBtnMap*, size_t, const uint8_t*, uint8_t, uint8_t)),
    API_VARIABLE(subghz_custom_btn_map_1_2_4_8, SubGhzCustomBtnMap[4]),
    API_VARIABLE(subghz_custom_btn_map_1_2_4_8_3, SubGhzCustomBtnMap[5])));

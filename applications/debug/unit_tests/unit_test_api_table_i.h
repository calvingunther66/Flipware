#include <update_util/resources/manifest.h>
#include <targets/f7/furi_hal/furi_hal_nfc_i.h>
#include <FreeRTOS.h>
#include <FreeRTOS-Kernel/include/queue.h>
#include <task.h>

#include <rpc/rpc_i.h>
#include <flipper.pb.h>
#include <gui/view_i.h>

static constexpr auto unit_tests_api_table = sort(create_array_t<sym_entry>(
    API_METHOD(view_input, bool, (View*, InputEvent*)),
    API_METHOD(resource_manifest_reader_alloc, ResourceManifestReader*, (Storage*)),
    API_METHOD(resource_manifest_reader_free, void, (ResourceManifestReader*)),
    API_METHOD(resource_manifest_reader_open, bool, (ResourceManifestReader*, const char*)),
    API_METHOD(resource_manifest_reader_next, ResourceManifestEntry*, (ResourceManifestReader*)),
    API_METHOD(resource_manifest_reader_previous, ResourceManifestEntry*, (ResourceManifestReader*)),
    /* In a module slot: list these, and those of Sub-GHz below, in SLOT_TEST_SYMBOLS in firmware.scons too */
    API_SLOT_SYMBOL(slix_process_iso15693_3_error, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(mf_classic_nested_dict_batch_add_nonce, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(mf_classic_nested_dict_batch_free, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(mf_classic_nested_dict_batch_init, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(mf_classic_poller_search_dicts_for_nonce_batch, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(mf_classic_poller_search_dicts_for_nonce_key, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(texkom_decode_intervals, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(texkom_update_crc, ModuleSlotIdNfc),
    API_SLOT_SYMBOL(texkom_make_blank, ModuleSlotIdNfc),
    API_METHOD(furi_hal_nfc_iso14443a_listener_tx_timeout_ms, uint32_t, (size_t)),
    API_METHOD(rpc_system_storage_get_error, PB_CommandStatus, (FS_Error)),
    API_METHOD(rpc_system_storage_get_stats, void, (RpcStorageStats*)),
    API_METHOD(rpc_system_storage_reset_stats, void, (void)),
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
    API_SLOT_SYMBOL(subghz_custom_btn_remap, ModuleSlotIdSubGhz),
    API_SLOT_SYMBOL(subghz_custom_btn_remap_ext, ModuleSlotIdSubGhz),
    API_SLOT_SYMBOL(subghz_custom_btn_map_1_2_4_8, ModuleSlotIdSubGhz),
    API_SLOT_SYMBOL(subghz_custom_btn_map_1_2_4_8_3, ModuleSlotIdSubGhz)));

#include "js_bus_common.h"
#include <furi_hal_i2c.h>

static bool js_i2c_parse_addr(struct mjs* mjs, uint32_t* addr) {
    mjs_val_t addr_arg = mjs_arg(mjs, 0);
    if(!mjs_is_number(addr_arg)) {
        js_ret_bad_args(mjs, "Addr must be a number");
        return false;
    }
    *addr = mjs_get_int32(mjs, addr_arg);
    return true;
}

static void js_i2c_is_device_ready(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 1, 2)) return;

    uint32_t addr = 0;
    if(!js_i2c_parse_addr(mjs, &addr)) return;

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 1, 1, &timeout)) return;

    furi_hal_i2c_acquire(&furi_hal_i2c_handle_external);
    bool ready = furi_hal_i2c_is_device_ready(&furi_hal_i2c_handle_external, addr, timeout);
    furi_hal_i2c_release(&furi_hal_i2c_handle_external);

    mjs_return(mjs, mjs_mk_boolean(mjs, ready));
}

static void js_i2c_write(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 2, 3)) return;

    uint32_t addr = 0;
    if(!js_i2c_parse_addr(mjs, &addr)) return;

    JsBusTxBuf tx_buf;
    if(!js_bus_parse_tx_buf(mjs, 1, &tx_buf)) return;

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 2, 1, &timeout)) {
        js_bus_tx_buf_free(&tx_buf);
        return;
    }

    furi_hal_i2c_acquire(&furi_hal_i2c_handle_external);
    bool result =
        furi_hal_i2c_tx(&furi_hal_i2c_handle_external, addr, tx_buf.data, tx_buf.len, timeout);
    furi_hal_i2c_release(&furi_hal_i2c_handle_external);

    js_bus_tx_buf_free(&tx_buf);
    mjs_return(mjs, mjs_mk_boolean(mjs, result));
}

static void js_i2c_read(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 2, 3)) return;

    uint32_t addr = 0;
    if(!js_i2c_parse_addr(mjs, &addr)) return;

    size_t rx_len = 0;
    if(!js_bus_parse_rx_len(mjs, 1, &rx_len)) return;
    uint8_t* rx_buf = malloc(rx_len);

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 2, 1, &timeout)) {
        free(rx_buf);
        return;
    }

    furi_hal_i2c_acquire(&furi_hal_i2c_handle_external);
    bool result = furi_hal_i2c_rx(&furi_hal_i2c_handle_external, addr, rx_buf, rx_len, timeout);
    furi_hal_i2c_release(&furi_hal_i2c_handle_external);

    mjs_val_t ret = MJS_UNDEFINED;
    if(result) {
        ret = mjs_mk_array_buf(mjs, (char*)rx_buf, rx_len);
    }
    free(rx_buf);
    mjs_return(mjs, ret);
}

static void js_i2c_write_read(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 3, 4)) return;

    uint32_t addr = 0;
    if(!js_i2c_parse_addr(mjs, &addr)) return;

    JsBusTxBuf tx_buf;
    if(!js_bus_parse_tx_buf(mjs, 1, &tx_buf)) return;

    size_t rx_len = 0;
    if(!js_bus_parse_rx_len(mjs, 2, &rx_len)) {
        js_bus_tx_buf_free(&tx_buf);
        return;
    }
    uint8_t* rx_buf = malloc(rx_len);

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 3, 1, &timeout)) {
        js_bus_tx_buf_free(&tx_buf);
        free(rx_buf);
        return;
    }

    furi_hal_i2c_acquire(&furi_hal_i2c_handle_external);
    bool result = furi_hal_i2c_trx(
        &furi_hal_i2c_handle_external, addr, tx_buf.data, tx_buf.len, rx_buf, rx_len, timeout);
    furi_hal_i2c_release(&furi_hal_i2c_handle_external);

    mjs_val_t ret = MJS_UNDEFINED;
    if(result) {
        ret = mjs_mk_array_buf(mjs, (char*)rx_buf, rx_len);
    }
    js_bus_tx_buf_free(&tx_buf);
    free(rx_buf);
    mjs_return(mjs, ret);
}

static void* js_i2c_create(struct mjs* mjs, mjs_val_t* object, JsModules* modules) {
    UNUSED(modules);
    mjs_val_t i2c_obj = mjs_mk_object(mjs);
    mjs_set(mjs, i2c_obj, "isDeviceReady", ~0, MJS_MK_FN(js_i2c_is_device_ready));
    mjs_set(mjs, i2c_obj, "write", ~0, MJS_MK_FN(js_i2c_write));
    mjs_set(mjs, i2c_obj, "read", ~0, MJS_MK_FN(js_i2c_read));
    mjs_set(mjs, i2c_obj, "writeRead", ~0, MJS_MK_FN(js_i2c_write_read));
    *object = i2c_obj;

    return (void*)1;
}

static const JsModuleDescriptor js_i2c_desc = {
    "i2c",
    js_i2c_create,
    NULL,
    NULL,
};

static const FlipperAppPluginDescriptor i2c_plugin_descriptor = {
    .appid = PLUGIN_APP_ID,
    .ep_api_version = PLUGIN_API_VERSION,
    .entry_point = &js_i2c_desc,
};

const FlipperAppPluginDescriptor* js_i2c_ep(void) {
    return &i2c_plugin_descriptor;
}

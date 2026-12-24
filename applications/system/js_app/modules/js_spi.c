#include "js_bus_common.h"
#include <furi_hal_spi.h>

typedef struct {
    bool acquired_bus;
} JsSpiInst;

static JsSpiInst* get_this_ctx(struct mjs* mjs) {
    mjs_val_t obj_inst = mjs_get(mjs, mjs_get_this(mjs), INST_PROP_NAME, ~0);
    JsSpiInst* spi = mjs_get_ptr(mjs, obj_inst);
    furi_assert(spi);
    return spi;
}

static void js_spi_acquire(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 0, 0)) return;
    JsSpiInst* spi = get_this_ctx(mjs);
    if(!spi->acquired_bus) {
        furi_hal_spi_acquire(&furi_hal_spi_bus_handle_external);
        spi->acquired_bus = true;
    }
    mjs_return(mjs, MJS_UNDEFINED);
}

static void js_spi_release(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 0, 0)) return;
    JsSpiInst* spi = get_this_ctx(mjs);
    if(spi->acquired_bus) {
        furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
        spi->acquired_bus = false;
    }
    mjs_return(mjs, MJS_UNDEFINED);
}

static bool js_spi_is_acquired(struct mjs* mjs) {
    JsSpiInst* spi = get_this_ctx(mjs);
    return spi->acquired_bus;
}

static void js_spi_write(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 1, 2)) return;

    JsBusTxBuf tx_buf;
    if(!js_bus_parse_tx_buf(mjs, 0, &tx_buf)) return;

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 1, 1, &timeout)) {
        js_bus_tx_buf_free(&tx_buf);
        return;
    }

    if(!js_spi_is_acquired(mjs)) {
        furi_hal_spi_acquire(&furi_hal_spi_bus_handle_external);
    }
    bool result =
        furi_hal_spi_bus_tx(&furi_hal_spi_bus_handle_external, tx_buf.data, tx_buf.len, timeout);
    if(!js_spi_is_acquired(mjs)) {
        furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
    }

    js_bus_tx_buf_free(&tx_buf);
    mjs_return(mjs, mjs_mk_boolean(mjs, result));
}

static void js_spi_read(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 1, 2)) return;

    size_t rx_len = 0;
    if(!js_bus_parse_rx_len(mjs, 0, &rx_len)) return;

    uint8_t* rx_buf = malloc(rx_len);

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 1, 1, &timeout)) {
        free(rx_buf);
        return;
    }

    if(!js_spi_is_acquired(mjs)) {
        furi_hal_spi_acquire(&furi_hal_spi_bus_handle_external);
    }
    bool result = furi_hal_spi_bus_rx(&furi_hal_spi_bus_handle_external, rx_buf, rx_len, timeout);
    if(!js_spi_is_acquired(mjs)) {
        furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
    }

    mjs_val_t ret = MJS_UNDEFINED;
    if(result) {
        ret = mjs_mk_array_buf(mjs, (char*)rx_buf, rx_len);
    }
    free(rx_buf);
    mjs_return(mjs, ret);
}

static void js_spi_write_read(struct mjs* mjs) {
    if(!js_bus_check_arg_count_range(mjs, 1, 2)) return;

    JsBusTxBuf tx_buf;
    if(!js_bus_parse_tx_buf(mjs, 0, &tx_buf)) return;

    uint8_t* rx_buf = malloc(tx_buf.len); // RX and TX are same length for SPI writeRead.

    uint32_t timeout = 0;
    if(!js_bus_parse_optional_timeout(mjs, 1, 1, &timeout)) {
        js_bus_tx_buf_free(&tx_buf);
        free(rx_buf);
        return;
    }

    if(!js_spi_is_acquired(mjs)) {
        furi_hal_spi_acquire(&furi_hal_spi_bus_handle_external);
    }
    bool result = furi_hal_spi_bus_trx(
        &furi_hal_spi_bus_handle_external, tx_buf.data, rx_buf, tx_buf.len, timeout);
    if(!js_spi_is_acquired(mjs)) {
        furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
    }

    mjs_val_t ret = MJS_UNDEFINED;
    if(result) {
        ret = mjs_mk_array_buf(mjs, (char*)rx_buf, tx_buf.len);
    }
    js_bus_tx_buf_free(&tx_buf);
    free(rx_buf);
    mjs_return(mjs, ret);
}

static void* js_spi_create(struct mjs* mjs, mjs_val_t* object, JsModules* modules) {
    UNUSED(modules);
    JsSpiInst* spi = (JsSpiInst*)malloc(sizeof(JsSpiInst));
    spi->acquired_bus = false;
    mjs_val_t spi_obj = mjs_mk_object(mjs);
    mjs_set(mjs, spi_obj, INST_PROP_NAME, ~0, mjs_mk_foreign(mjs, spi));
    mjs_set(mjs, spi_obj, "acquire", ~0, MJS_MK_FN(js_spi_acquire));
    mjs_set(mjs, spi_obj, "release", ~0, MJS_MK_FN(js_spi_release));
    mjs_set(mjs, spi_obj, "write", ~0, MJS_MK_FN(js_spi_write));
    mjs_set(mjs, spi_obj, "read", ~0, MJS_MK_FN(js_spi_read));
    mjs_set(mjs, spi_obj, "writeRead", ~0, MJS_MK_FN(js_spi_write_read));
    *object = spi_obj;

    furi_hal_spi_bus_handle_init(&furi_hal_spi_bus_handle_external);
    return (void*)spi;
}

static void js_spi_destroy(void* inst) {
    JsSpiInst* spi = (JsSpiInst*)inst;
    if(spi->acquired_bus) {
        furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
    }
    free(spi);
    furi_hal_spi_bus_handle_deinit(&furi_hal_spi_bus_handle_external);
}

static const JsModuleDescriptor js_spi_desc = {
    "spi",
    js_spi_create,
    js_spi_destroy,
    NULL,
};

static const FlipperAppPluginDescriptor spi_plugin_descriptor = {
    .appid = PLUGIN_APP_ID,
    .ep_api_version = PLUGIN_API_VERSION,
    .entry_point = &js_spi_desc,
};

const FlipperAppPluginDescriptor* js_spi_ep(void) {
    return &spi_plugin_descriptor;
}

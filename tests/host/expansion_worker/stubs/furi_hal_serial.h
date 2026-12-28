#pragma once
#include "furi_hal_serial_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FURI_HAL_SERIAL_DMA_BUFFER_SIZE (256u)

typedef enum {
    FuriHalSerialRxEventData = (1 << 0),
    FuriHalSerialRxEventIdle = (1 << 1),
    FuriHalSerialRxEventFrameError = (1 << 2),
    FuriHalSerialRxEventNoiseError = (1 << 3),
    FuriHalSerialRxEventOverrunError = (1 << 4),
} FuriHalSerialRxEvent;

typedef void (*FuriHalSerialDmaRxCallback)(
    FuriHalSerialHandle* handle,
    FuriHalSerialRxEvent event,
    size_t data_len,
    void* context);

void furi_hal_serial_init(FuriHalSerialHandle* handle, uint32_t baud);
bool furi_hal_serial_is_baud_rate_supported(FuriHalSerialHandle* handle, uint32_t baud);
void furi_hal_serial_set_br(FuriHalSerialHandle* handle, uint32_t baud);
void furi_hal_serial_dma_rx_start(
    FuriHalSerialHandle* handle,
    FuriHalSerialDmaRxCallback callback,
    void* context,
    bool report_errors);
void furi_hal_serial_dma_rx_stop(FuriHalSerialHandle* handle);
size_t furi_hal_serial_dma_rx(FuriHalSerialHandle* handle, uint8_t* data, size_t len);
bool furi_hal_serial_dma_tx(
    FuriHalSerialHandle* handle,
    const uint8_t* buffer,
    size_t buffer_size,
    bool wait_complete);

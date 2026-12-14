#pragma once
#include <furi.h>

typedef struct SubGhzDevice SubGhzDevice;

typedef enum {
    FuriHalSubGhzPresetCustom = 0,
} FuriHalSubGhzPreset;

typedef enum {
    SubGhzTxAllowed = 0,
} SubGhzTx;

#define SUBGHZ_DEVICE_CC1101_INT_NAME     "cc1101_int"
#define SUBGHZ_DEVICE_CC1101_EXT_NAME     "cc1101_ext"

void subghz_devices_init(void);
void subghz_devices_deinit(void);
const SubGhzDevice* subghz_devices_get_by_name(const char* name);
const char* subghz_devices_get_name(const SubGhzDevice* device);
bool subghz_devices_is_connect(const SubGhzDevice* device);
void subghz_devices_begin(const SubGhzDevice* device);
void subghz_devices_end(const SubGhzDevice* device);
void subghz_devices_reset(const SubGhzDevice* device);
void subghz_devices_idle(const SubGhzDevice* device);
void subghz_devices_sleep(const SubGhzDevice* device);
void subghz_devices_load_preset(
    const SubGhzDevice* device,
    FuriHalSubGhzPreset preset,
    uint8_t* preset_data);
uint32_t subghz_devices_set_frequency(const SubGhzDevice* device, uint32_t frequency);
void subghz_devices_flush_rx(const SubGhzDevice* device);
bool subghz_devices_set_tx(const SubGhzDevice* device);
void subghz_devices_start_async_rx(const SubGhzDevice* device, void* cb, void* ctx);
void subghz_devices_stop_async_rx(const SubGhzDevice* device);
bool subghz_devices_start_async_tx(const SubGhzDevice* device, void* cb, void* ctx);
void subghz_devices_stop_async_tx(const SubGhzDevice* device);
void subghz_devices_set_async_mirror_pin(const SubGhzDevice* device, const GpioPin* pin);
float subghz_devices_get_rssi(const SubGhzDevice* device);
bool subghz_devices_is_frequency_valid(const SubGhzDevice* device, uint32_t frequency);
SubGhzTx subghz_devices_check_tx(const SubGhzDevice* device, uint32_t frequency);

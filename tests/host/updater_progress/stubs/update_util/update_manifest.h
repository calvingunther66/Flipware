#pragma once

#include <furi.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    union {
        struct {
            uint8_t type;
        } version;
    };
} UpdateManifestRadioVersion;

typedef struct {
    uint32_t manifest_version;
    uint8_t target;
    FuriString* radio_image;
    FuriString* firmware_dfu_image;
    FuriString* resource_bundle;
    FuriString* splash_file;
    UpdateManifestRadioVersion radio_version;
    bool has_obdata;
} UpdateManifest;

UpdateManifest* update_manifest_alloc(void);
void update_manifest_free(UpdateManifest* update_manifest);
bool update_manifest_init(UpdateManifest* update_manifest, const char* manifest_filename);
bool update_manifest_has_obdata(UpdateManifest* update_manifest);

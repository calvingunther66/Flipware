#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <lib/toolbox/simple_array.h>

#define MF_DESFIRE_APP_ID_SIZE (3)

typedef enum {
    MfDesfireFileTypeStandard = 0,
    MfDesfireFileTypeBackup = 1,
    MfDesfireFileTypeValue = 2,
    MfDesfireFileTypeLinearRecord = 3,
    MfDesfireFileTypeCyclicRecord = 4,
    MfDesfireFileTypeTransactionMac = 5,
} MfDesfireFileType;

typedef uint8_t MfDesfireFileId;

typedef struct {
    MfDesfireFileType type;
    union {
        struct {
            uint32_t size;
        } data;
    };
} MfDesfireFileSettings;

typedef struct {
    SimpleArray* data;
} MfDesfireFileData;

typedef struct {
    uint8_t data[MF_DESFIRE_APP_ID_SIZE];
} MfDesfireApplicationId;

typedef struct MfDesfireApplication {
    MfDesfireApplicationId app_id;
    MfDesfireFileId file_id;
    bool has_file_settings;
    MfDesfireFileSettings file_settings;
    bool has_file_data;
    MfDesfireFileData file_data;
} MfDesfireApplication;

typedef struct {
    bool has_app;
    MfDesfireApplication app;
} MfDesfireData;

const MfDesfireApplication*
    mf_desfire_get_application(const MfDesfireData* data, const MfDesfireApplicationId* app_id);
const MfDesfireFileSettings*
    mf_desfire_get_file_settings(const MfDesfireApplication* data, const MfDesfireFileId* file_id);
const MfDesfireFileData*
    mf_desfire_get_file_data(const MfDesfireApplication* data, const MfDesfireFileId* file_id);

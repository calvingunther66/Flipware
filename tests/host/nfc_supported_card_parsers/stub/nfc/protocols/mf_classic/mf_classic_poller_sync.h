#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <nfc/nfc.h>

#define MF_CLASSIC_BLOCK_SIZE (16U)
#define MF_CLASSIC_KEY_SIZE   (6U)
#define MF_CLASSIC_1K_BLOCKS  (64U)
#define MF_CLASSIC_1K_SECTORS (16U)

typedef enum {
    MfClassicTypeMini,
    MfClassicType1k,
    MfClassicType4k,
} MfClassicType;

typedef enum {
    MfClassicKeyTypeA,
    MfClassicKeyTypeB,
} MfClassicKeyType;

typedef enum {
    MfClassicErrorNone,
    MfClassicErrorNotPresent,
} MfClassicError;

typedef struct {
    uint8_t data[MF_CLASSIC_KEY_SIZE];
} MfClassicKey;

typedef struct {
    uint8_t data[MF_CLASSIC_BLOCK_SIZE];
} MfClassicBlock;

typedef struct {
    MfClassicKey key_a;
    uint8_t access_bits[4];
    MfClassicKey key_b;
} MfClassicSectorTrailer;

typedef struct {
    uint64_t key_a_mask;
    uint64_t key_b_mask;
    MfClassicKey key_a[MF_CLASSIC_1K_SECTORS];
    MfClassicKey key_b[MF_CLASSIC_1K_SECTORS];
} MfClassicDeviceKeys;

typedef struct {
    MfClassicType type;
    MfClassicBlock block[MF_CLASSIC_1K_BLOCKS];
    uint64_t block_read_mask;
} MfClassicData;

MfClassicData* mf_classic_alloc(void);
void mf_classic_free(MfClassicData* data);
uint8_t mf_classic_get_first_block_num_of_sector(uint8_t sector);
size_t mf_classic_get_total_sectors_num(MfClassicType type);
bool mf_classic_is_block_read(const MfClassicData* data, uint8_t block_num);
const MfClassicSectorTrailer*
    mf_classic_get_sector_trailer_by_sector(const MfClassicData* data, uint8_t sector);

MfClassicError mf_classic_poller_sync_auth(
    Nfc* nfc,
    uint8_t block_num,
    const MfClassicKey* key,
    MfClassicKeyType key_type,
    void* context);
MfClassicError mf_classic_poller_sync_read_block(
    Nfc* nfc,
    uint8_t block_num,
    const MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicBlock* data);
MfClassicError mf_classic_poller_sync_detect_type(Nfc* nfc, MfClassicType* type);
MfClassicError
    mf_classic_poller_sync_read(Nfc* nfc, const MfClassicDeviceKeys* keys, MfClassicData* data);

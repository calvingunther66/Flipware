#pragma once

#include <nfc/nfc.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <stdint.h>

MfClassicError mf_classic_poller_sync_auth(
    Nfc* nfc,
    uint8_t block_num,
    const MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicAuthContext* data);

MfClassicError mf_classic_poller_sync_detect_type(Nfc* nfc, MfClassicType* type);

MfClassicError
    mf_classic_poller_sync_read(Nfc* nfc, const MfClassicDeviceKeys* keys, MfClassicData* data);

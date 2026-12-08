/*
 * Full CTAPHID transport layer (CTAP1 MSG + CTAP2 CBOR, KEEPALIVE, CANCEL).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "../ctap1/u2f.h"
#include "../ctap2/ctap2.h"

typedef struct Ctaphid Ctaphid;

typedef enum {
    CtaphidKeepaliveProcessing = 1,
    CtaphidKeepaliveUpNeeded = 2,
} CtaphidKeepaliveStatus;

Ctaphid* ctaphid_start(U2fData* u2f_inst, Fido2Engine* fido2_inst);

void ctaphid_stop(Ctaphid* ctaphid);

/**
 * Send a CTAPHID_KEEPALIVE packet on the active CBOR transaction's CID
 * and poll for CTAPHID_CANCEL or concurrent CHANNEL_BUSY packets.
 * Returns true if CTAPHID_CANCEL was received for the active CID.
 */
bool ctaphid_poll_cancel_and_keepalive(Ctaphid* ctaphid, CtaphidKeepaliveStatus status);

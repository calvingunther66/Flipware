/*
 * FIDO2 AAGUID and local packed self-attestation (separate from factory U2F cert).
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "types.h"

const uint8_t* fido2_attestation_get_aaguid(void);

bool fido2_attestation_ensure_ready(const char* store_dir);

bool fido2_attestation_load_cert_der(
    const char* store_dir,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len);

bool fido2_attestation_sign_parts(
    const char* store_dir,
    const uint8_t* first,
    size_t first_len,
    const uint8_t* second,
    size_t second_len,
    uint8_t* out_sig,
    size_t out_capacity,
    size_t* out_sig_len);

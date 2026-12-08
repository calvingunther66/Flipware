/*
 * FIDO2 AAGUID and local packed self-attestation (separate from factory U2F cert).
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#include "attestation.h"

#include <stdlib.h>
#include <string.h>

#include "../store/passkey_store.h"
#include "crypto.h"

#define ATT_KEY_FILE    "att_key.dat"
#define ATT_CERT_FILE   "att_cert.der"
#define ATT_KEY_MAGIC   0x41545432UL
#define ATT_KEY_VERSION 1U

/*
 * Documented Flipware FIDO2 AAGUID:
 * 464c5057-3246-4944-4f32-303030303031 ("FLPW2FIDO2000001")
 */
static const uint8_t fido2_aaguid[FIDO2_AAGUID_LEN] = {
    0x46,
    0x4C,
    0x50,
    0x57,
    0x32,
    0x46,
    0x49,
    0x44,
    0x4F,
    0x32,
    0x30,
    0x30,
    0x30,
    0x30,
    0x30,
    0x31,
};

typedef struct {
    uint32_t magic;
    uint8_t priv_key[FIDO2_PRIVATE_KEY_LEN];
    uint8_t pad[12];
} AttKeySeal;
_Static_assert(sizeof(AttKeySeal) == 48, "AttKeySeal must be 48 bytes");

typedef struct {
    uint32_t version;
    uint8_t iv[FIDO2_WRAP_IV_LEN];
    uint8_t sealed[sizeof(AttKeySeal)];
} AttKeyFile;

typedef struct {
    uint8_t* data;
    size_t len;
    size_t cap;
} DerBuf;

static bool der_append(DerBuf* b, const void* p, size_t n) {
    if(b->len + n > b->cap) return false;
    memcpy(b->data + b->len, p, n);
    b->len += n;
    return true;
}

static size_t der_len_bytes(size_t v) {
    if(v < 0x80) return 1;
    if(v <= 0xFF) return 2;
    return 3;
}

static bool der_wrap_tlv(DerBuf* b, uint8_t tag) {
    size_t lbytes = der_len_bytes(b->len);
    size_t hdr = 1 + lbytes;
    if(b->len + hdr > b->cap) return false;
    memmove(b->data + hdr, b->data, b->len);
    b->data[0] = tag;
    if(lbytes == 1) {
        b->data[1] = (uint8_t)b->len;
    } else if(lbytes == 2) {
        b->data[1] = 0x81;
        b->data[2] = (uint8_t)b->len;
    } else {
        b->data[1] = 0x82;
        b->data[2] = (uint8_t)(b->len >> 8);
        b->data[3] = (uint8_t)b->len;
    }
    b->len += hdr;
    return true;
}

static bool der_append_tlv(DerBuf* b, uint8_t tag, const uint8_t* val, size_t len) {
    uint8_t hdr[4];
    hdr[0] = tag;
    size_t lbytes = der_len_bytes(len);
    if(lbytes == 1) {
        hdr[1] = (uint8_t)len;
    } else if(lbytes == 2) {
        hdr[1] = 0x81;
        hdr[2] = (uint8_t)len;
    } else {
        hdr[1] = 0x82;
        hdr[2] = (uint8_t)(len >> 8);
        hdr[3] = (uint8_t)len;
    }
    return der_append(b, hdr, 1 + lbytes) && der_append(b, val, len);
}

static bool der_build_self_signed_p256_cert(
    const uint8_t priv[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t pub_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t pub_y[FIDO2_PUBLIC_KEY_LEN],
    uint8_t* cert_out,
    size_t cert_cap,
    size_t* cert_len) {
    /* Minimal X.509 v3 self-signed certificate with ECDSA-SHA256 & P-256 SPKI */
    static const uint8_t version_v3[] = {0x02, 0x01, 0x02};
    static const uint8_t alg_ecdsa_sha256[] = {
        0x30, 0x0A, 0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02};
    static const uint8_t rdn_cn_flipware[] = {0x30, 0x1A, 0x31, 0x18, 0x30, 0x16, 0x06,
                                              0x03, 0x55, 0x04, 0x03, 0x0C, 0x0F, 'F',
                                              'l',  'i',  'p',  'w',  'a',  'r',  'e',
                                              ' ',  'F',  'I',  'D',  'O',  '2',  '!'};
    static const uint8_t validity[] = {0x30, 0x1E, 0x17, 0x0D, '2', '6', '0',  '1',  '0', '1', '0',
                                       '0',  '0',  '0',  '0',  '0', 'Z', 0x17, 0x0D, '4', '9', '1',
                                       '2',  '3',  '1',  '2',  '3', '5', '9',  '5',  '9', 'Z'};
    static const uint8_t spki_alg[] = {0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48,
                                       0xCE, 0x3D, 0x02, 0x01, 0x06, 0x08, 0x2A,
                                       0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
    static const uint8_t ext_basic_constraints[] = {
        0xA3,
        0x10,
        0x30,
        0x0E,
        0x30,
        0x0C,
        0x06,
        0x03,
        0x55,
        0x1D,
        0x13,
        0x01,
        0x01,
        0xFF,
        0x04,
        0x02,
        0x30,
        0x00};

    uint8_t tbs_buf[384];
    DerBuf tbs = {.data = tbs_buf, .len = 0, .cap = sizeof(tbs_buf)};

    uint8_t serial[8];
    fido2_crypto_random(serial, sizeof(serial));
    serial[0] = (serial[0] & 0x7F) | 0x01;

    uint8_t spki_buf[96];
    DerBuf spki = {.data = spki_buf, .len = 0, .cap = sizeof(spki_buf)};
    uint8_t pub_bitstr[66];
    pub_bitstr[0] = 0x00;
    pub_bitstr[1] = 0x04;
    memcpy(pub_bitstr + 2, pub_x, FIDO2_PUBLIC_KEY_LEN);
    memcpy(pub_bitstr + 2 + FIDO2_PUBLIC_KEY_LEN, pub_y, FIDO2_PUBLIC_KEY_LEN);
    if(!der_append(&spki, spki_alg, sizeof(spki_alg)) ||
       !der_append_tlv(&spki, 0x03, pub_bitstr, sizeof(pub_bitstr)) ||
       !der_wrap_tlv(&spki, 0x30)) {
        return false;
    }

    if(!der_append_tlv(&tbs, 0xA0, version_v3, sizeof(version_v3)) ||
       !der_append_tlv(&tbs, 0x02, serial, sizeof(serial)) ||
       !der_append(&tbs, alg_ecdsa_sha256, sizeof(alg_ecdsa_sha256)) ||
       !der_append(&tbs, rdn_cn_flipware, sizeof(rdn_cn_flipware)) ||
       !der_append(&tbs, validity, sizeof(validity)) ||
       !der_append(&tbs, rdn_cn_flipware, sizeof(rdn_cn_flipware)) ||
       !der_append(&tbs, spki.data, spki.len) ||
       !der_append(&tbs, ext_basic_constraints, sizeof(ext_basic_constraints)) ||
       !der_wrap_tlv(&tbs, 0x30)) {
        return false;
    }

    uint8_t sig[72];
    size_t sig_len = 0;
    if(!fido2_crypto_p256_sign_msg_der(priv, tbs.data, tbs.len, sig, sizeof(sig), &sig_len)) {
        return false;
    }

    uint8_t sig_bitstr[73];
    sig_bitstr[0] = 0x00;
    memcpy(sig_bitstr + 1, sig, sig_len);

    DerBuf cert = {.data = cert_out, .len = 0, .cap = cert_cap};
    if(!der_append(&cert, tbs.data, tbs.len) ||
       !der_append(&cert, alg_ecdsa_sha256, sizeof(alg_ecdsa_sha256)) ||
       !der_append_tlv(&cert, 0x03, sig_bitstr, 1 + sig_len) || !der_wrap_tlv(&cert, 0x30)) {
        return false;
    }

    *cert_len = cert.len;
    return true;
}

static bool
    fido2_attestation_load_priv(const char* store_dir, uint8_t out_priv[FIDO2_PRIVATE_KEY_LEN]) {
    AttKeyFile file;
    size_t got = 0;
    if(!passkey_store_read_file(store_dir, ATT_KEY_FILE, (uint8_t*)&file, sizeof(file), &got) ||
       got != sizeof(file) || file.version != ATT_KEY_VERSION) {
        return false;
    }
    AttKeySeal plain;
    bool ok = fido2_crypto_enclave_unseal(file.iv, file.sealed, (uint8_t*)&plain, sizeof(plain));
    fido2_crypto_secure_zero(&file, sizeof(file));
    if(!ok || plain.magic != ATT_KEY_MAGIC) {
        fido2_crypto_secure_zero(&plain, sizeof(plain));
        return false;
    }
    memcpy(out_priv, plain.priv_key, FIDO2_PRIVATE_KEY_LEN);
    fido2_crypto_secure_zero(&plain, sizeof(plain));
    return true;
}

const uint8_t* fido2_attestation_get_aaguid(void) {
    return fido2_aaguid;
}

bool fido2_attestation_ensure_ready(const char* store_dir) {
    if(!store_dir) return false;
    if(!fido2_crypto_enclave_ensure()) return false;

    uint8_t priv[FIDO2_PRIVATE_KEY_LEN];
    uint8_t dummy[FIDO2_ATTESTATION_CERT_MAX];
    size_t dummy_len = 0;
    if(fido2_attestation_load_priv(store_dir, priv) &&
       passkey_store_read_file(store_dir, ATT_CERT_FILE, dummy, sizeof(dummy), &dummy_len) &&
       dummy_len > 0) {
        fido2_crypto_secure_zero(priv, sizeof(priv));
        return true;
    }
    fido2_crypto_secure_zero(priv, sizeof(priv));

    uint8_t pub_x[FIDO2_PUBLIC_KEY_LEN];
    uint8_t pub_y[FIDO2_PUBLIC_KEY_LEN];
    if(!fido2_crypto_p256_generate_keypair(priv, pub_x, pub_y)) {
        return false;
    }

    uint8_t* cert = malloc(FIDO2_ATTESTATION_CERT_MAX);
    if(!cert) {
        fido2_crypto_secure_zero(priv, sizeof(priv));
        return false;
    }
    size_t cert_len = 0;
    bool ok = der_build_self_signed_p256_cert(
        priv, pub_x, pub_y, cert, FIDO2_ATTESTATION_CERT_MAX, &cert_len);
    if(ok) {
        AttKeySeal seal = {.magic = ATT_KEY_MAGIC};
        memcpy(seal.priv_key, priv, FIDO2_PRIVATE_KEY_LEN);
        AttKeyFile kf = {.version = ATT_KEY_VERSION};
        fido2_crypto_random(kf.iv, sizeof(kf.iv));
        ok =
            fido2_crypto_enclave_seal(kf.iv, (const uint8_t*)&seal, kf.sealed, sizeof(seal)) &&
            passkey_store_atomic_write(store_dir, ATT_KEY_FILE, (const uint8_t*)&kf, sizeof(kf)) &&
            passkey_store_atomic_write(store_dir, ATT_CERT_FILE, cert, cert_len);
        fido2_crypto_secure_zero(&seal, sizeof(seal));
        fido2_crypto_secure_zero(&kf, sizeof(kf));
    }
    fido2_crypto_secure_zero(priv, sizeof(priv));
    free(cert);
    return ok;
}

bool fido2_attestation_load_cert_der(
    const char* store_dir,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    if(!fido2_attestation_ensure_ready(store_dir)) return false;
    return passkey_store_read_file(store_dir, ATT_CERT_FILE, out, out_capacity, out_len);
}

bool fido2_attestation_sign_parts(
    const char* store_dir,
    const uint8_t* first,
    size_t first_len,
    const uint8_t* second,
    size_t second_len,
    uint8_t* out_sig,
    size_t out_capacity,
    size_t* out_sig_len) {
    if(!fido2_attestation_ensure_ready(store_dir)) return false;
    uint8_t priv[FIDO2_PRIVATE_KEY_LEN];
    if(!fido2_attestation_load_priv(store_dir, priv)) return false;
    bool ok = fido2_crypto_p256_sign_parts_der(
        priv, first, first_len, second, second_len, out_sig, out_capacity, out_sig_len);
    fido2_crypto_secure_zero(priv, sizeof(priv));
    return ok;
}

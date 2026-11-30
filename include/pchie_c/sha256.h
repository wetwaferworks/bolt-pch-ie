/* Bolt PCHIE (C port) - SHA-256 (FIPS 180-4). Deterministic, no locks, host CPU only.
 * Port of src/Sha256.cpp. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_SHA256_H
#define PCHIE_C_SHA256_H
#include <stddef.h>
#include <stdint.h>

#define PCHIE_SHA256_BYTES 32u

typedef struct pchie_sha256 {
    uint32_t state[8];
    uint64_t total_bytes;
    uint8_t buf[64];
    uint32_t buflen;
} pchie_sha256_ctx;

void pchie_sha256_init(pchie_sha256_ctx *s);
void pchie_sha256_update(pchie_sha256_ctx *s, const void *data, size_t n);
void pchie_sha256_final(pchie_sha256_ctx *s, uint8_t out[PCHIE_SHA256_BYTES]);
void pchie_sha256(const void *data, size_t n, uint8_t out[PCHIE_SHA256_BYTES]);

#endif

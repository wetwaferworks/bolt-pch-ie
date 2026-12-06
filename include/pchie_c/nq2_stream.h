/* Bolt PCHIE (C port) - the NanoTensor (.nq2) model feed: streaming weight delivery into
 * the harness (JD's scope extension, Dec 5, 2026).
 *
 * The metacognate model is constantly fed via NanoTensor; this module is the reader that
 * does the feeding. It opens a real NTSE .nq2 pack (the uniform container, format
 * version 3: magic "NQ2\0", block 128, uniform flag 8, U4/U6/U8), parses its tensor
 * directory from the container header, and streams every tensor's codes then scales, in
 * pack order, to a sink callback in fixed-size chunks. The stream is VERIFIED as it
 * flows: per-tensor FNV-1a hashes over the codes and scales bytes (NTSE's own scheme:
 * seed 1469598103934665603, prime 1099511628211, as in NTSE's u_pack.h) and the pack's
 * generation chain (FNV-1a over "NQ2U" | bits | tensor count | per-tensor
 * name/rows/cols | per-tensor codes then scales) are recomputed and compared against
 * the identity the pack carries in its header and, when supplied, its .nq2manifest.
 * Byte counts are checked against the header's directory exactly.
 *
 * Deterministic: the same pack streams the same bytes and the same hashes on every run.
 * Pure C, no clocks, no randomness. The harness-side entry point that journals the feed
 * is pchie_metacognate_system_feed_pack (pchie_c/metacognate.h).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_NQ2_STREAM_H
#define PCHIE_C_NQ2_STREAM_H
#include "pchie_c/common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char name[128];
    uint32_t rows, cols, ngr; /* ngr: groups per row (cols in blocks of 128) */
    uint64_t coff, cbytes;    /* codes range in the file */
    uint64_t soff, sbytes;    /* scales range in the file */
} pchie_nq2_tensor;

typedef struct pchie_nq2_pack pchie_nq2_pack;

/* Open a pack and parse + validate its container header. False (and *err set) on any
 * inconsistency: wrong magic, version not 3, block not 128, not a uniform pack,
 * bit width not 4/6/8, entry table not 1<<bits, or a truncated directory. */
bool pchie_nq2_open(const char *path, pchie_nq2_pack **out, pchie_err *err);
void pchie_nq2_close(pchie_nq2_pack *p);

int pchie_nq2_bits(const pchie_nq2_pack *p);              /* 4, 6, or 8 */
uint32_t pchie_nq2_count(const pchie_nq2_pack *p);        /* tensor count */
uint64_t pchie_nq2_generation(const pchie_nq2_pack *p);   /* generation hash from the header */
uint64_t pchie_nq2_total_weights(const pchie_nq2_pack *p);
uint64_t pchie_nq2_body_offset(const pchie_nq2_pack *p);
/* The size of the whole pack file in bytes. It is larger than the tensor bytes the stream
 * delivers (codes + scales): the container header, the tensor directory and the 256-byte
 * alignment padding between ranges are not streamed. */
uint64_t pchie_nq2_file_bytes(const pchie_nq2_pack *p);
const pchie_nq2_tensor *pchie_nq2_tensor_at(const pchie_nq2_pack *p, uint32_t i);

/* Which part of a tensor a delivered chunk belongs to. */
enum { PCHIE_NQ2_PART_CODES = 0, PCHIE_NQ2_PART_SCALES = 1 };

/* The model slot's mouth: chunks arrive in pack order (tensor by tensor, codes then
 * scales), offset is the chunk's offset within that part. Return false to stop the
 * stream (the feed then fails). */
typedef bool (*pchie_nq2_sink)(void *ctx, uint32_t tensor, int part, uint64_t offset, const uint8_t *bytes,
                               size_t len);

typedef struct {
    uint64_t total_bytes;          /* every byte delivered to the sink */
    uint64_t generation_recomputed;/* the generation chain folded over the streamed bytes */
    bool generation_ok;            /* recomputed == the header's generation hash */
    uint32_t tensors_done;
} pchie_nq2_receipt;

/* Stream the whole pack to the sink. When codes_fnv / scales_fnv are non-NULL they must
 * each have room for pchie_nq2_count() entries and receive the per-tensor FNV-1a hashes
 * (the values the pack's .nq2manifest carries as codes_fnv / scales_fnv). The receipt
 * reports the byte total and whether the generation chain reproduced the pack identity.
 * A short read anywhere is a hard failure, never a zero-filled success. */
bool pchie_nq2_stream_all(pchie_nq2_pack *p, pchie_nq2_sink sink, void *ctx, uint64_t *codes_fnv,
                          uint64_t *scales_fnv, pchie_nq2_receipt *receipt, pchie_err *err);

/* Verify a streamed pack against its .nq2manifest (the identity NTSE's converter wrote
 * beside the pack): generation, bit width, tensor count, and every tensor's codes/scales
 * FNV must match. *ok receives the verdict; detail (when given) names the first mismatch. */
bool pchie_nq2_manifest_check(const char *manifest_path, const pchie_nq2_pack *p, const uint64_t *codes_fnv,
                              const uint64_t *scales_fnv, uint64_t generation_recomputed, bool *ok, char *detail,
                              size_t detail_cap, pchie_err *err);

#endif

/* Bolt PCHIE (C port) - shape limits of the CUDA backend, host-only so they are testable without a GPU
 * (port of pchie_cuda_limits.h). Lives in the core: the C fallback and test_cuda_limits do not need accel/.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include "pchie_c/cuda_limits.h"
#include "pchie_c/g4_kernels.h"

uint64_t pchie_cuda_matvec_blocks(uint32_t type, uint64_t ne0) {
    switch (type) {
    case 8: return ne0 / 32;
    case 12: return ne0 / 256;
    case 14: return ne0 / 256;
    default: return 0;
    }
}
const char *pchie_cuda_matvec_shape_why(uint32_t type, uint64_t ne0, uint64_t ne1) {
    if (ne0 == 0 || ne1 == 0 || ne0 > (1u << 30) || ne1 > (1u << 30)) return "weight shape out of range";
    switch (type) {
    case 8:
    case 12:
    case 14: {
        const uint64_t blk = type == 8 ? 32 : 256;
        if (ne0 % blk != 0) return "row is not a whole number of blocks";
        if (pchie_cuda_matvec_blocks(type, ne0) > (uint64_t)PCHIE_CU_MV_MAX_BLOCKS)
            return "row has more blocks than the CUDA matvec holds in shared memory";
        return NULL;
    }
    case 30:
        if (ne0 % 8 != 0) return "BF16 row is not a multiple of 8 (the matvec reads 8 at a time)";
        return NULL;
    default: return "weight type the CUDA matvec does not run";
    }
}
pchie_cuda_scratch_dims pchie_cuda_scratch_dims_of(const pchie_g4_config *C) {
    pchie_cuda_scratch_dims d;
    d.head_dim = (size_t)(C->hd_global > C->hd_swa ? C->hd_global : C->hd_swa);
    d.q_floats = (size_t)C->n_head * d.head_dim;
    d.kv_floats = (size_t)C->n_head_kv * d.head_dim;
    size_t a = (size_t)C->d_ff;
    if ((size_t)C->d_model > a) a = (size_t)C->d_model;
    if ((size_t)C->d_ple > a) a = (size_t)C->d_ple;
    if (d.q_floats > a) a = d.q_floats;
    d.act_width = a;
    d.xq_bytes = sizeof(pchie_block_q8_0) * ((a + 31) / 32) + sizeof(pchie_block_q8_k) * ((a + PCHIE_QK_K - 1) / PCHIE_QK_K);
    return d;
}

/* Bolt PCHIE (C port) - shape limits of the CUDA backend, host-only so they are testable without a GPU
 * (port of pchie_cuda_limits.h). The matvec kernels keep one partial sum per block of a row in shared memory
 * (sb[warps][PCHIE_CU_MV_MAX_BLOCKS]) and add them in order in lane 0, so a row with more blocks is refused at
 * backend init (the caller then runs on the CPU). Scratch is sized from the widest head and matvec input. */
#ifndef PCHIE_C_CUDA_LIMITS_H
#define PCHIE_C_CUDA_LIMITS_H
#include "pchie_c/g4_cuda_ops.h"
#include "pchie_c/gemma4.h"
#include <stddef.h>
#include <stdint.h>
/* Blocks per row the matvec kernel walks for this ggml type; 0 for a type it does not run. */
uint64_t pchie_cuda_matvec_blocks(uint32_t type, uint64_t ne0);
/* NULL when the CUDA matvec can run this weight; otherwise the reason (cuda_matvec_shape_ok == false). */
const char *pchie_cuda_matvec_shape_why(uint32_t type, uint64_t ne0, uint64_t ne1);
typedef struct pchie_cuda_scratch_dims {
    size_t head_dim, q_floats, kv_floats, act_width, xq_bytes;
} pchie_cuda_scratch_dims;
pchie_cuda_scratch_dims pchie_cuda_scratch_dims_of(const pchie_g4_config *C);
#endif

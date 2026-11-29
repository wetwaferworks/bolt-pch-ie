/* Bolt PCHIE (C port) - install the NanoQuant CUDA factorizer hook (plain C ABI).
 * Linked only into CUDA_NQ=1 builds. The .cu provides pchie_nq_factorize_cuda,
 * pchie_nq_query_cuda and pchie_nq_cuda_available.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie/pchie_nanoquant.h"

pchie_nq_status pchie_nq_factorize_cuda(const float *w, int rows, int cols, const float *d_in, const float *d_out,
                                        const pchie_nq_config *cfg, int rank, int8_t *u_sign, int8_t *v_sign, float *s1,
                                        float *s2, pchie_nq_stats *stats, char *error, size_t errcap);

pchie_nq_cuda_factorize_fn pchie_nq_cuda_factorize_hook = pchie_nq_factorize_cuda;

/* Bolt PCHIE (C port) - NanoQuant CUDA hook in a C-only build: none. The optional accel module
 * (accel/cuda/pchie_nanoquant_cuda.cu) installs pchie_nq_cuda_factorize_hook and provides
 * pchie_nq_query_cuda / pchie_nq_cuda_available. Zero CUDA dependency.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie/pchie_nanoquant.h"
#include <string.h>

pchie_nq_cuda_factorize_fn pchie_nq_cuda_factorize_hook = NULL;

pchie_nq_cuda_info pchie_nq_query_cuda(void) {
    pchie_nq_cuda_info info;
    memset(&info, 0, sizeof info);
    return info;
}

int pchie_nq_cuda_available(void) { return 0; }

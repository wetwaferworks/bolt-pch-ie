/* Bolt PCHIE (C port) - pchie_hemispheres on the Gemma 4 runtime (port of tools/pchie_hemispheres.cpp).
 *   pchie_hemispheres_c [--backend c|cuda] probe|run ...   (the C++ tool's arguments follow unchanged)
 * Default backend: cuda in a CUDA=1 build (as the C++ tool, which always used CudaBackend), else c.
 * The synthetic test backend is the separate pchie_hemispheres_synthetic program.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana. */
#include "pchie_c/g4_hemi.h"
#include "pchie_c/gemma4.h"
#include <stdio.h>
#include <string.h>

#ifndef PCHIE_TOOL_ENTRY
#define PCHIE_TOOL_ENTRY main
#endif
int PCHIE_TOOL_ENTRY(int argc, char **argv);
int PCHIE_TOOL_ENTRY(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    const char *rt = pchie_g4_cuda_built() ? "cuda" : "c";
    if (argc > 2 && strcmp(argv[1], "--backend") == 0) {
        rt = argv[2];
        argv[2] = argv[0];
        argc -= 2;
        argv += 2;
    }
    pchie_hemi_backend b;
    pchie_err e = {{0}};
    if (!pchie_g4_hemi_backend(&b, rt, &e)) {
        fprintf(stderr, "pchie_hemispheres: %s\n", e.msg);
        return 2;
    }
    const int rc = pchie_hemispheres_main(argc, argv, &b);
    b.ops->destroy(b.self);
    return rc;
}

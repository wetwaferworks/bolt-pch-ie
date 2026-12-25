/* Bolt PCHIE (C port) - the Gemma 4 runtime as the hemispheres backend (the Runner of
 * tools/pchie_hemispheres.cpp and Gemma4OverlayTarget of src/hemispheres/Hemisphere.cpp).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. Original implementation: Cortana;
 * architecture: Jaydee Wetwork. */
#ifndef PCHIE_C_G4_HEMI_H
#define PCHIE_C_G4_HEMI_H
#define PCHIE_G4_HEMI_MIN_CAP 64
#include "pchie_c/hemi_driver.h"
/* runtime "c" (CPU only) or "cuda" (CudaBackend: layers below --tail-from on the GPU, 384 MiB reserve,
 * no GPU LM head, batch 1 - the C++ tool's cb.init(m, tail_from, 384, false, err, 1)). */
bool pchie_g4_hemi_backend(pchie_hemi_backend *b, const char *runtime, pchie_err *err);
#endif

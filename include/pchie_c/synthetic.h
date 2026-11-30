/* Synthetic CPU fixture backend only. Not Gemma4, not a substitute for real-model validation. */
#ifndef PCHIE_C_SYNTHETIC_H
#define PCHIE_C_SYNTHETIC_H
#include "pchie_c/hemi_driver.h"
bool pchie_synthetic_backend(pchie_hemi_backend *b, pchie_err *err);
/* Write deterministic, tiny Q4_K GGUF + PTN1 weights into an existing empty directory. */
bool pchie_synthetic_fixture(const char *dir, pchie_err *err);
#endif

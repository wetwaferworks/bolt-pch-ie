/* Bolt PCHIE (C port) - pchie_hemispheres on the synthetic CPU fixture backend (tests only;
 * not Gemma 4). pchie_hemispheres_c is the real tool. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/synthetic.h"
#include <stdio.h>

#ifndef PCHIE_TOOL_ENTRY
#define PCHIE_TOOL_ENTRY main
#endif
int PCHIE_TOOL_ENTRY(int argc, char **argv);
int PCHIE_TOOL_ENTRY(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    pchie_hemi_backend b;
    pchie_err e = {{0}};
    if (!pchie_synthetic_backend(&b, &e)) {
        fprintf(stderr, "%s\n", e.msg);
        return 1;
    }
    const int rc = pchie_hemispheres_main(argc, argv, &b);
    b.ops->destroy(b.self);
    return rc;
}

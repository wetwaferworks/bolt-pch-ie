/* Bolt PCHIE (C port) - writes the synthetic hemispheres fixture (GGUF + PTN1 + manifest). */
#include "pchie_c/synthetic.h"
#include <stdio.h>

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    pchie_err e = {{0}};
    if (argc != 2) {
        fprintf(stderr, "usage: make_synthetic EMPTY_DIR\n");
        return 2;
    }
    if (!pchie_synthetic_fixture(argv[1], &e)) {
        fprintf(stderr, "%s\n", e.msg);
        return 1;
    }
    return 0;
}

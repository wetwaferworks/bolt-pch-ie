/* Bolt PCHIE (C port) - transparency anchoring side tool. Port of tools path via anchoring/src/pchie_anchor.cpp (7227c05).
 * Usage: pchie_anchor <command> ...
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/anchor.h"
#include "pchie_c/common.h"
int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    return pchie_anchor_main(argc, argv);
}

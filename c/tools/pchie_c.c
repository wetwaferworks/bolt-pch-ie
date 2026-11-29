/* Bolt PCHIE (C port) - pchie_c: one program for every ported tool.
 *
 *   pchie_c hemispheres ...      same arguments and output as pchie_hemispheres
 *   pchie_c nanoquant ...        same as pchie_nanoquant (factor / reconstruct)
 *   pchie_c ternary-convert ...  same as pchie_ternary_convert
 *   pchie_c ternary-pack ...     same as pchie_ternary_pack
 *   pchie_c generate ...         same as pchie_generate_c (Gemma 4 GGUF generation gate)
 *
 * The sub-tool sees argv[0] set to its original program name, so its usage text and messages are
 * exactly those of the stand-alone tool. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include <stdio.h>
#include <string.h>

int pchie_hemispheres_entry(int argc, char **argv);
int pchie_nanoquant_entry(int argc, char **argv);
int pchie_ternary_convert_entry(int argc, char **argv);
int pchie_ternary_pack_entry(int argc, char **argv);
int pchie_generate_entry(int argc, char **argv);

typedef struct sub { const char *cmd, *prog; int (*entry)(int, char **); } sub;
static const sub kSubs[] = {{"hemispheres", "pchie_hemispheres", pchie_hemispheres_entry},
                            {"nanoquant", "pchie_nanoquant", pchie_nanoquant_entry},
                            {"ternary-convert", "pchie_ternary_convert", pchie_ternary_convert_entry},
                            {"ternary-pack", "pchie_ternary_pack", pchie_ternary_pack_entry},
                            {"generate", "pchie_generate", pchie_generate_entry}};

static int usage(void) {
    fprintf(stderr, "usage: pchie_c COMMAND [ARGS...]\ncommands:\n");
    for (size_t i = 0; i < sizeof kSubs / sizeof kSubs[0]; ++i) fprintf(stderr, "  %-16s (as %s)\n", kSubs[i].cmd, kSubs[i].prog);
    return 2;
}

void pchie_utf8_args(int *argc, char ***argv); /* pchie_c/common.h: UTF-8 arguments on Windows */
int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc < 2) return usage();
    for (size_t i = 0; i < sizeof kSubs / sizeof kSubs[0]; ++i) {
        if (strcmp(argv[1], kSubs[i].cmd) == 0) {
            static char prog[64];
            snprintf(prog, sizeof prog, "%s", kSubs[i].prog);
            argv[1] = prog;
            return kSubs[i].entry(argc - 1, argv + 1);
        }
    }
    return usage();
}

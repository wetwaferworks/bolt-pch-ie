/* Bolt PCHIE (C port) - thread-gate helper: N=64 and N=257 rollouts at the thread count given on the command line;
 * prints the combined digests (must be the same at every count). */
#include "pchie_c/spine.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    const uint32_t th = argc > 1 ? (uint32_t)atoi(argv[1]) : 1;
    static pchie_rollout_result r[257];
    const uint32_t ns[2] = {64, 257};
    for (int k = 0; k < 2; ++k) {
        if (!pchie_run_rollouts(ns[k], th, 0xB017C41E5EEDULL + (uint64_t)k, r)) { printf("rollouts failed\n"); return 1; }
        printf("rollouts N=%u digest=0x%016llX\n", ns[k], (unsigned long long)pchie_combine_rollout_digests(r, ns[k]));
    }
    return 0;
}

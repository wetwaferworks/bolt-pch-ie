/* Crew BM investigation helper: acquire a claim lock via the library primitive
 * and hold it, so crash injection can kill the holder mid-claim.
 * Usage: anchor_lock_hold <lock-path> <seconds>   (prints ACQUIRED, then sleeps) */
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s <lock-path> <seconds>\n", argv[0]); return 2; }
    pchie_anchor_lock lk;
    char err[160] = {0};
    if (!pchie_anchor_lock_acquire(&lk, argv[1], err, sizeof err)) {
        printf("ACQUIRE-FAILED %s\n", err);
        return 1;
    }
    printf("ACQUIRED %s\n", argv[1]);
    fflush(stdout);
    sleep((unsigned)atoi(argv[2]));
    pchie_anchor_lock_release(&lk);
    printf("RELEASED\n");
    return 0;
}

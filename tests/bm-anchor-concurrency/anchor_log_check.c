/* Crew BM investigation helper: verify an anchor log after an emit stress run.
 * Checks: record count, run-id uniqueness, prev-anchor linkage, and that the
 * latest STH covers every record (tree_size and root match).
 * Usage: anchor_log_check <log-dir> ; exit 0 iff all checks pass. */
#include "pchie_c/anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <log-dir>\n", argv[0]); return 2; }
    const char *err = "";
    pchie_anchor_log lg;
    if (!pchie_anchor_log_load(&lg, argv[1], &err)) { printf("LOAD-FAILED %s\n", err); return 2; }
    size_t nids = 0;
    char **idlist = calloc(lg.n ? lg.n : 1, sizeof *idlist);
    bool linked = true, uniq = true;
    for (size_t j = 0; j < lg.n; ++j) {
        pchie_anchor_record aj;
        if (!pchie_anchor_record_parse(lg.recs[j], &aj, &err)) { printf("PARSE-FAILED rec=%zu %s\n", j, err); return 2; }
        for (size_t k = 0; k < nids; ++k)
            if (aj.run_id && !strcmp(idlist[k], aj.run_id)) uniq = false;
        if (aj.run_id) idlist[nids++] = aj.run_id; /* leaked intentionally: aj freed below would dangle; keep simple */
        char expect[65];
        if (j == 0) { memset(expect, '0', 64); expect[64] = 0; }
        else {
            uint8_t h[32];
            pchie_sha256((const uint8_t *)lg.recs[j - 1], strlen(lg.recs[j - 1]), h);
            pchie_hex(h, 32, expect);
        }
        if (!aj.prev_anchor_sha256 || strcmp(aj.prev_anchor_sha256, expect) != 0) linked = false;
        /* do not free aj: run_id pointers are retained in idlist */
    }
    char lp[1200];
    snprintf(lp, sizeof lp, "%s/sth_latest.txt", argv[1]);
    char *raw = NULL; size_t rn = 0;
    if (!pchie_anchor_slurp(lp, &raw, &rn, &err)) { printf("STH-LOAD-FAILED %s\n", err); return 2; }
    char *lat = pchie_anchor_trim_dup(raw);
    pchie_sth latest; pchie_sth_init(&latest);
    if (!pchie_sth_parse(lat, &latest, &err)) { printf("STH-PARSE-FAILED %s\n", err); return 2; }
    uint8_t root[32];
    if (!pchie_anchor_log_root(&lg, lg.n, root, &err)) { printf("ROOT-FAILED %s\n", err); return 2; }
    const bool sth_ok = latest.tree_size == lg.n && memcmp(latest.root, root, 32) == 0;
    printf("LOGCHECK records=%zu uniq_ids=%d linked=%d sth_covers_all=%d (sth_size=%llu)\n",
           lg.n, uniq ? 1 : 0, linked ? 1 : 0, sth_ok ? 1 : 0, (unsigned long long)latest.tree_size);
    return (uniq && linked && sth_ok) ? 0 : 1;
}

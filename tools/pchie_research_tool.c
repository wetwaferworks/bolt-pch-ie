#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/* Bolt PCHIE (C port) - research side tool. Port of tools/pchie_research_tool.cpp (7227c05).
 *   pchie_research_tool freeze OUT LOG [LOG ...]   freeze a dynamics model from research side-chain logs
 *   pchie_research_tool verify LOG                 re-walk one research side-chain log
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include "pchie_c/harness.h"
#include "pchie_c/research.h"
#include <stdio.h>
#include <sys/types.h>
#include <stdlib.h>
#include <string.h>
#include "pchie_c/posix_compat.h"

static int field(const char *line, const char *key, long long *out) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\":", key);
    const char *p = strstr(line, k);
    if (!p) return 0;
    char *end = NULL;
    *out = strtoll(p + strlen(k), &end, 10);
    return end != p + strlen(k);
}
static int ufield(const char *line, const char *key, unsigned long long *out) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\":", key);
    const char *p = strstr(line, k);
    if (!p) return 0;
    char *end = NULL;
    *out = strtoull(p + strlen(k), &end, 10);
    return end != p + strlen(k);
}

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc >= 3 && strcmp(argv[1], "verify") == 0) {
        char head[65];
        size_t lines = 0;
        pchie_buf err;
        pchie_buf_init(&err);
        if (!pchie_side_log_verify(argv[2], head, &lines, &err)) {
            printf("research log: FAIL (%s)\n", pchie_buf_cstr(&err));
            pchie_buf_free(&err);
            return 1;
        }
        printf("research log: OK lines=%zu head=%s\n", lines, head);
        pchie_buf_free(&err);
        return 0;
    }
    if (argc < 4 || strcmp(argv[1], "freeze") != 0) {
        printf("usage: pchie_research_tool freeze OUT LOG [LOG ...] | verify LOG\n");
        return 2;
    }
    pchie_dyn_trainer trainer;
    pchie_dyn_trainer_init(&trainer);
    size_t used = 0;
    for (int i = 3; i < argc; ++i) {
        char head[65];
        size_t lines = 0;
        pchie_buf err;
        pchie_buf_init(&err);
        if (!pchie_side_log_verify(argv[i], head, &lines, &err)) {
            printf("refused %s: %s\n", argv[i], pchie_buf_cstr(&err));
            pchie_buf_free(&err);
            pchie_dyn_trainer_free(&trainer);
            return 1;
        }
        pchie_buf_free(&err);
        FILE *in = fopen(argv[i], "rb");
        if (!in) {
            printf("refused %s: cannot read\n", argv[i]);
            pchie_dyn_trainer_free(&trainer);
            return 1;
        }
        char *line = NULL;
        size_t cap = 0;
        ssize_t n;
        while ((n = getline(&line, &cap, in)) >= 0) {
            if (n > 0 && line[n - 1] == '\n') line[n - 1] = 0;
            if (!strstr(line, "\"event\":\"transition\"")) continue;
            unsigned long long st = 0, nx = 0;
            long long a = 0, r = 0;
            if (!ufield(line, "state", &st) || !field(line, "action", &a) || !ufield(line, "next", &nx) ||
                !field(line, "reward_q20", &r) || a < 0 || a > 255) {
                printf("bad transition line in %s\n", argv[i]);
                free(line);
                fclose(in);
                pchie_dyn_trainer_free(&trainer);
                return 1;
            }
            pchie_transition tr = {st, (uint8_t)a, nx, (int32_t)r};
            if (!pchie_dyn_trainer_add(&trainer, &tr)) {
                printf("bad transition line in %s\n", argv[i]);
                free(line);
                fclose(in);
                pchie_dyn_trainer_free(&trainer);
                return 1;
            }
            ++used;
        }
        free(line);
        fclose(in);
    }
    pchie_frozen_dyn model;
    pchie_frozen_dyn_init(&model);
    pchie_lookahead_cfg cfg = pchie_lookahead_cfg_default();
    if (!pchie_dyn_freeze(&trainer, &cfg, &model)) {
        printf("cannot write %s\n", argv[2]);
        pchie_frozen_dyn_free(&model);
        pchie_dyn_trainer_free(&trainer);
        return 1;
    }
    pchie_buf body;
    pchie_buf_init(&body);
    if (!pchie_frozen_dyn_canonical(&model, &body)) {
        printf("cannot write %s\n", argv[2]);
        pchie_buf_free(&body);
        pchie_frozen_dyn_free(&model);
        pchie_dyn_trainer_free(&trainer);
        return 1;
    }
    FILE *out = fopen(argv[2], "wb");
    int wok = 0;
    if (out) {
        wok = fwrite(body.data, 1, body.len, out) == body.len && fputc('\n', out) != EOF && fclose(out) == 0;
        if (!wok && out) fclose(out);
    }
    if (!wok) {
        printf("cannot write %s\n", argv[2]);
        pchie_buf_free(&body);
        pchie_frozen_dyn_free(&model);
        pchie_dyn_trainer_free(&trainer);
        return 1;
    }
    printf("frozen: transitions=%zu entries=%zu sha256=%s\n", used, pchie_frozen_dyn_size(&model), model.sha);
    pchie_buf_free(&body);
    pchie_frozen_dyn_free(&model);
    pchie_dyn_trainer_free(&trainer);
    return 0;
}

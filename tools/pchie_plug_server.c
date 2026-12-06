#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/* Bolt PCHIE (C port) - the harness game plugs over stdin/stdout, one JSON object per line, for the thin
 * Gymnasium adapter in tools/gym. Port of tools/pchie_plug_server.cpp (7227c05).
 * Off the official path and outside every hashed path: it writes no chain or side chain, reads no keys,
 * and opens no network connection.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include "pchie_c/game_plug.h"
#include "pchie_c/harness.h"
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <stdlib.h>
#include <string.h>
#include "pchie_c/posix_compat.h"

static int field(const char *line, const char *key, char *out, size_t cap) {
    char k[64];
    snprintf(k, sizeof k, "\"%s\"", key);
    const char *p = strstr(line, k);
    if (!p) return 0;
    p = strchr(p + strlen(k), ':');
    if (!p) return 0;
    ++p;
    while (*p == ' ' || *p == '\t') ++p;
    if (!*p) return 0;
    if (*p == '"') {
        size_t n = 0;
        for (const char *i = p + 1; *i; ++i) {
            if (*i == '\\' && i[1]) { if (n + 1 < cap) out[n++] = *++i; continue; }
            if (*i == '"') { out[n] = 0; return 1; }
            if (n + 1 < cap) out[n++] = *i;
        }
        return 0;
    }
    size_t n = 0;
    while (*p && *p != ',' && *p != '}' && *p != ' ') {
        if (n + 1 < cap) out[n++] = *p;
        ++p;
    }
    out[n] = 0;
    return n > 0;
}

static int to_u64(const char *s, uint64_t *v) {
    if (!s || !s[0] || strlen(s) > 20) return 0;
    *v = 0;
    for (const char *c = s; *c; ++c) {
        if (*c < '0' || *c > '9') return 0;
        *v = *v * 10 + (uint64_t)(*c - '0');
    }
    return 1;
}

static int q(pchie_buf *o, const char *s) {
    return pchie_buf_append_str(o, "\"") && pchie_json_escape(o, s, strlen(s)) && pchie_buf_append_str(o, "\"");
}

static int obs_json(pchie_buf *o, const pchie_plug_obs *obs) {
    return pchie_buf_append_str(o, "{\"text\":") && q(o, pchie_buf_cstr((pchie_buf *)&obs->text)) &&
           pchie_buf_append_str(o, ",\"glyphs\":") && q(o, pchie_buf_cstr((pchie_buf *)&obs->glyphs)) &&
           pchie_buf_printf(o, ",\"cols\":%d,\"rows\":%d}", obs->glyph_cols, obs->glyph_rows);
}

static void reply_buf(pchie_buf *o) {
    fwrite(o->data, 1, o->len, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}
static void fail_msg(const char *e) {
    pchie_buf o;
    pchie_buf_init(&o);
    if (pchie_buf_append_str(&o, "{\"ok\":false,\"err\":") && q(&o, e) && pchie_buf_append_str(&o, "}")) reply_buf(&o);
    pchie_buf_free(&o);
}

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    (void)argv;
    pchie_game *game = NULL;
    int n_actions = 0;
    int reset_done = 0;
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, stdin)) >= 0) {
        if (n > 0 && line[n - 1] == '\n') line[n - 1] = 0;
        if (strlen(line) > 4096) { fail_msg("line too long"); continue; }
        char cmd[32];
        if (!field(line, "cmd", cmd, sizeof cmd)) { fail_msg("no cmd"); continue; }
        if (strcmp(cmd, "list") == 0) {
            pchie_buf o;
            pchie_buf_init(&o);
            pchie_buf_append_str(&o, "{\"ok\":true,\"plugs\":[");
            for (int i = 0; i < PCHIE_N_PLUGS; ++i) {
                if (i) pchie_buf_append_str(&o, ",");
                q(&o, pchie_plug_names[i]);
            }
            pchie_buf_append_str(&o, "]}");
            reply_buf(&o);
            pchie_buf_free(&o);
        } else if (strcmp(cmd, "make") == 0) {
            char name[128];
            if (!field(line, "plug", name, sizeof name)) { fail_msg("make needs plug"); continue; }
            if (game) { pchie_game_destroy(game); game = NULL; }
            reset_done = 0;
            pchie_buf err;
            pchie_buf_init(&err);
            game = pchie_make_plug(name, &err);
            if (!game) {
                fail_msg(pchie_buf_cstr(&err));
                pchie_buf_free(&err);
                continue;
            }
            pchie_buf_free(&err);
            const pchie_plug_info *i = game->ops->info(game);
            n_actions = (int)i->n_actions;
            pchie_buf o;
            pchie_buf_init(&o);
            pchie_buf_append_str(&o, "{\"ok\":true,\"info\":{\"name\":");
            q(&o, i->name);
            pchie_buf_append_str(&o, ",\"version\":");
            q(&o, i->version);
            pchie_buf_append_str(&o, ",\"family\":");
            q(&o, i->family);
            pchie_buf_printf(&o, ",\"stub\":%s,\"actions\":[", i->stub ? "true" : "false");
            for (size_t k = 0; k < i->n_actions; ++k) {
                if (k) pchie_buf_append_str(&o, ",");
                q(&o, i->actions[k]);
            }
            pchie_buf_append_str(&o, "],\"instructions\":");
            q(&o, i->instructions);
            pchie_buf_append_str(&o, "}}");
            reply_buf(&o);
            pchie_buf_free(&o);
        } else if (strcmp(cmd, "reset") == 0) {
            if (!game) { fail_msg("make a plug first"); continue; }
            char sv[32];
            uint64_t seed = 0;
            if (field(line, "seed", sv, sizeof sv) && strcmp(sv, "null") != 0 && !to_u64(sv, &seed)) {
                fail_msg("seed must be a whole number");
                continue;
            }
            pchie_plug_obs o;
            pchie_plug_obs_init(&o);
            if (!game->ops->reset(game, seed, &o)) {
                pchie_plug_obs_free(&o);
                fail_msg("reset failed");
                continue;
            }
            reset_done = 1;
            char digest[65];
            digest[0] = 0;
            (void)game->ops->state_digest(game, digest);
            pchie_buf r;
            pchie_buf_init(&r);
            pchie_buf_append_str(&r, "{\"ok\":true,\"obs\":");
            obs_json(&r, &o);
            pchie_buf_printf(&r, ",\"state\":\"%s\"}", digest);
            reply_buf(&r);
            pchie_buf_free(&r);
            pchie_plug_obs_free(&o);
        } else if (strcmp(cmd, "step") == 0) {
            if (!game || !reset_done) { fail_msg("reset first"); continue; }
            char av[32];
            uint64_t a = 0;
            if (!field(line, "action", av, sizeof av) || !to_u64(av, &a) || a >= (uint64_t)n_actions) {
                fail_msg("action out of range");
                continue;
            }
            pchie_plug_step s;
            memset(&s, 0, sizeof s);
            pchie_plug_obs_init(&s.obs);
            if (!game->ops->step(game, (int)a, &s)) {
                pchie_plug_obs_free(&s.obs);
                fail_msg("step failed");
                continue;
            }
            char digest[65];
            digest[0] = 0;
            (void)game->ops->state_digest(game, digest);
            pchie_buf r;
            pchie_buf_init(&r);
            pchie_buf_append_str(&r, "{\"ok\":true,\"obs\":");
            obs_json(&r, &s.obs);
            pchie_buf_printf(&r, ",\"reward\":%d,\"terminated\":%s,\"success\":%s,\"action_ok\":%s,\"state\":\"%s\"}",
                             (int)s.reward, s.done ? "true" : "false", s.success ? "true" : "false",
                             s.action_ok ? "true" : "false", digest);
            reply_buf(&r);
            pchie_buf_free(&r);
            pchie_plug_obs_free(&s.obs);
        } else if (strcmp(cmd, "grade") == 0) {
            if (!game || !reset_done) { fail_msg("reset first"); continue; }
            pchie_plug_grade g;
            memset(&g, 0, sizeof g);
            game->ops->grade(game, &g);
            pchie_buf r;
            pchie_buf_init(&r);
            pchie_buf_printf(&r, "{\"ok\":true,\"success\":%s,\"progress\":%d,\"target\":%d}",
                             g.success ? "true" : "false", (int)g.progress, (int)g.target);
            reply_buf(&r);
            pchie_buf_free(&r);
        } else if (strcmp(cmd, "close") == 0) {
            pchie_buf r;
            pchie_buf_init(&r);
            pchie_buf_append_str(&r, "{\"ok\":true}");
            reply_buf(&r);
            pchie_buf_free(&r);
            if (game) pchie_game_destroy(game);
            free(line);
            return 0;
        } else {
            fail_msg("unknown cmd");
        }
    }
    if (game) pchie_game_destroy(game);
    free(line);
    return 0;
}

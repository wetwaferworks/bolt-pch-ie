/* Bolt PCHIE (C port) - write the L6 v0 stub labels with canonical SHA-256 hashes (port of
 * reasoning/scripts/write_l6_stubs.py). Stubs only. The label hash is SHA-256 of the canonical JSON (fixed key
 * order, no spaces); the file is the canonical JSON with "label_hash" appended, then "\n".
 * Usage: pchie_write_l6_stubs OUT_DIR   (the Python wrote <repo>/reasoning/data/labels/v0; give that path)
 * Strings are escaped as Python's json.dumps(..., ensure_ascii=False) does.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/common.h"
#include "pchie_c/sha256.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir((p), 0777)
#endif

typedef struct {
    const char *example_id, *status, *schema_version, *world;
    int radius;
    const char *cells[3];
    int x, y;
    const char *heading, *subgoal;
    const char *history_tail[4]; int n_hist;
    const char *proposed_plan[4]; int n_plan;
    const char *proposal_source, *coherence_label;
    const char *reason_codes[3]; int n_reason;
    const char *preferred_method; /* NULL -> null */
    const char *labeler;
    const char *reviewed_by;      /* NULL -> null */
    const char *notes;
} stub;

static const stub STUBS[5] = {
    {"L6-v0-001", "STUB_AWAITING_JD_REVIEW", "l6-label-v0", "synthetic", 1, {"UWU", "FVF", "UWU"}, 1, 1, "E", "ReachExit",
     {"E", "W", "E"}, 3, {"W"}, 1, "model", "incoherent", {"IMMEDIATE_LOOP", "REVISITS_WITHOUT_NEW_INFO"}, 2,
     "follow_corridor", "stub", NULL, "STUB. Illustrates the nav1-style back-and-forth loop."},
    {"L6-v0-002", "STUB_AWAITING_JD_REVIEW", "l6-label-v0", "synthetic", 1, {"UFU", "WVW", "UFU"}, 1, 1, "N", "Explore",
     {"N"}, 1, {"follow_corridor"}, 1, "symbolic", "coherent", {"LEGAL_UNDER_BELIEF", "EXPLORES_UNKNOWN"}, 2,
     "follow_corridor", "stub", NULL, "STUB. Corridor N-S, walls E/W; continuing is coherent."},
    {"L6-v0-003", "STUB_AWAITING_JD_REVIEW", "l6-label-v0", "StageA", 1, {"UFU", "PVF", "UFU"}, 1, 1, "W", "ReachExit",
     {"W"}, 1, {"W"}, 1, "model", "incoherent", {"MOVES_INTO_KNOWN_PIT"}, 1, "turn_and_reobserve", "stub", NULL,
     "STUB. Pit visible to the west; stepping in is never coherent."},
    {"L6-v0-004", "STUB_AWAITING_JD_REVIEW", "l6-label-v0", "LithoKraft_vision", 1, {"UUU", "WVU", "UWU"}, 1, 1, "E",
     "ReachExit", {NULL}, 0, {"S", "S", "E"}, 3, "symbolic", "incoherent", {"MOVES_INTO_KNOWN_WALL", "USES_HIDDEN_INFO"}, 2,
     "probe_unknown", "stub", NULL,
     "STUB. Plan assumes cells beyond the view; south is a seen wall. Vision path forbids hidden info."},
    {"L6-v0-005", "STUB_AWAITING_JD_REVIEW", "l6-label-v0", "synthetic", 1, {"WFW", "FVU", "WFW"}, 1, 1, "N", "ReachExit",
     {"N", "N"}, 2, {"E"}, 1, "ncm", "uncertain", {"LEGAL_UNDER_BELIEF", "EXPLORES_UNKNOWN"}, 2, "probe_unknown", "stub",
     NULL, "STUB. Junction; any open direction is defensible without more view. Shows the 'uncertain' label."},
};

static bool jq(pchie_buf *b, const char *s) { /* json.dumps(s, ensure_ascii=False) */
    bool ok = pchie_buf_append_str(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p && ok; ++p) {
        switch (*p) {
        case '"': ok = pchie_buf_append_str(b, "\\\""); break;
        case '\\': ok = pchie_buf_append_str(b, "\\\\"); break;
        case '\n': ok = pchie_buf_append_str(b, "\\n"); break;
        case '\r': ok = pchie_buf_append_str(b, "\\r"); break;
        case '\t': ok = pchie_buf_append_str(b, "\\t"); break;
        case '\b': ok = pchie_buf_append_str(b, "\\b"); break;
        case '\f': ok = pchie_buf_append_str(b, "\\f"); break;
        default:
            if (*p < 0x20) ok = pchie_buf_printf(b, "\\u%04x", (unsigned)*p);
            else ok = pchie_buf_append(b, p, 1);
        }
    }
    return ok && pchie_buf_append_str(b, "\"");
}
static bool jarr(pchie_buf *b, const char *const *v, int n) {
    bool ok = pchie_buf_append_str(b, "[");
    for (int i = 0; i < n && ok; ++i) ok = (i == 0 || pchie_buf_append_str(b, ",")) && jq(b, v[i]);
    return ok && pchie_buf_append_str(b, "]");
}
static bool jopt(pchie_buf *b, const char *s) { return s ? jq(b, s) : pchie_buf_append_str(b, "null"); }
#define K(lit) pchie_buf_append_str(b, lit)
static bool canonical(pchie_buf *b, const stub *e) {
    return K("{") && K("\"example_id\":") && jq(b, e->example_id) && K(",") && K("\"status\":") && jq(b, e->status) &&
           K(",") && K("\"schema_version\":") && jq(b, e->schema_version) && K(",") && K("\"world\":") &&
           jq(b, e->world) && K(",") && K("\"observation\":{") && pchie_buf_printf(b, "\"radius\":%d,", e->radius) &&
           K("\"cells\":") && jarr(b, e->cells, 3) && K(",") && K("\"pose\":{") &&
           pchie_buf_printf(b, "\"x\":%d,\"y\":%d,", e->x, e->y) && K("\"heading\":") && jq(b, e->heading) &&
           K("}}") && K(",") && K("\"subgoal\":") && jq(b, e->subgoal) && K(",") && K("\"history_tail\":") &&
           jarr(b, e->history_tail, e->n_hist) && K(",") && K("\"proposed_plan\":") &&
           jarr(b, e->proposed_plan, e->n_plan) && K(",") && K("\"proposal_source\":") && jq(b, e->proposal_source) &&
           K(",") && K("\"coherence_label\":") && jq(b, e->coherence_label) && K(",") && K("\"reason_codes\":") &&
           jarr(b, e->reason_codes, e->n_reason) && K(",") && K("\"preferred_method\":") &&
           jopt(b, e->preferred_method) && K(",") && K("\"labeler\":") && jq(b, e->labeler) && K(",") &&
           K("\"reviewed_by\":") && jopt(b, e->reviewed_by) && K(",") && K("\"notes\":") && jq(b, e->notes) && K("}");
}
static bool mkdir_p(const char *dir) {
    char tmp[4096];
    const size_t n = strlen(dir);
    if (n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, dir, n + 1);
    for (size_t i = 1; i <= n; ++i) {
        if (tmp[i] == '/' || tmp[i] == '\\' || tmp[i] == 0) {
            const char c = tmp[i];
            tmp[i] = 0;
            if (!(i == 2 && tmp[1] == ':') && MKDIR(tmp) != 0 && errno != EEXIST) return false;
            tmp[i] = c;
        }
    }
    return true;
}
int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: pchie_write_l6_stubs OUT_DIR\n"); return 2; }
    if (!mkdir_p(argv[1])) { fprintf(stderr, "cannot create %s\n", argv[1]); return 1; }
    for (int k = 0; k < 5; ++k) {
        pchie_buf c, path;
        pchie_buf_init(&c); pchie_buf_init(&path);
        if (!canonical(&c, &STUBS[k])) { fprintf(stderr, "out of memory\n"); return 1; }
        uint8_t d[32];
        pchie_sha256(c.data, c.len, d);
        char h[65];
        static const char *x = "0123456789abcdef";
        for (int i = 0; i < 32; ++i) { h[2 * i] = x[d[i] >> 4]; h[2 * i + 1] = x[d[i] & 15]; }
        h[64] = 0;
        c.len -= 1; /* drop the closing brace, append label_hash */
        if (!pchie_buf_append_str(&c, ",\"label_hash\":\"") || !pchie_buf_append_str(&c, h) || !pchie_buf_append_str(&c, "\"}\n") ||
            !pchie_buf_printf(&path, "%s/%s.json", argv[1], STUBS[k].example_id)) { fprintf(stderr, "out of memory\n"); return 1; }
        FILE *f = fopen(pchie_buf_cstr(&path), "wb");
        if (!f || fwrite(c.data, 1, c.len, f) != c.len || fclose(f) != 0) { fprintf(stderr, "cannot write %s\n", pchie_buf_cstr(&path)); return 1; }
        printf("%s %s %s\n", STUBS[k].example_id, h, pchie_buf_cstr(&path));
        pchie_buf_free(&c); pchie_buf_free(&path);
    }
    return 0;
}

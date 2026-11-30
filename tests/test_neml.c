/* Bolt PCHIE (C port) - episodic memory ledger (NEML) checks. Port of tests/pchie_neml_test.cpp (7227c05).
 * No model forward pass; the token cap uses Little Nemo's real tokenizer when the model file is found
 * (otherwise a stricter stand-in, and it says so). Every ledger here lives in a throwaway folder under
 * the system temp folder; the user's ledger is never touched.
 *
 * Lock-section deviation (see docs/notes/locks-and-backends.md): the C port refuses a second writer immediately
 * instead of waiting on an OS file lock. Those six check lines differ; every other line must match the
 * C++ no-model oracle. */
#if !defined(_WIN32) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "pchie_c/chain.h"
#include "pchie_c/gemma4.h"
#include "pchie_c/gguf.h"
#include "pchie_c/headless_maze.h"
#include "pchie_c/neml.h"
#include "pchie_c/nemo_model.h"
#include "pchie_c/search.h"
#include <errno.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[NEML] %-78s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void set_env(const char *k, const char *v) {
    if (v) setenv(k, v, 1);
    else unsetenv(k);
}
static void rm_rf(const char *path) {
    DIR *d = opendir(path);
    if (!d) { (void)unlink(path); return; }
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sub[4096];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        rm_rf(sub);
    }
    closedir(d);
    (void)rmdir(path);
}
static bool mkdir_p(const char *path) {
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; ++p) {
        if (*p == '/') {
            *p = 0;
            (void)mkdir(buf, 0755);
            *p = '/';
        }
    }
    return mkdir(buf, 0755) == 0 || errno == EEXIST;
}
static pchie_neml_config cfg_in(const char *name) {
    pchie_neml_config c;
    pchie_neml_config_init(&c);
    snprintf(c.dir, sizeof c.dir, "/tmp/pchie-neml-test/%s", name);
    rm_rf(c.dir);
    return c;
}
static pchie_neml_receipt mk(int i, bool exit_ok, int nev) {
    pchie_neml_recorder r;
    pchie_neml_recorder_init(&r);
    for (int k = 0; k < nev; ++k)
        pchie_neml_recorder_event(&r, (uint8_t)(k % 3), 3 * k + 1, (uint8_t)(100 + k), k, -k, "unit_event_tag_long_xx",
                                  (uint8_t)(k % 4));
    if (exit_ok) pchie_neml_recorder_event(&r, PCHIE_NEML_EXIT_FOUND, 3 * nev + 2, 255, 9, 9, "exit", PCHIE_NEML_DIR_NONE);
    char note[64];
    snprintf(note, sizeof note, "unit receipt %d padding", i);
    pchie_neml_receipt rc = pchie_neml_recorder_finish(&r, 1700000000u + (uint32_t)i, 40 + i, exit_ok, note);
    rc.maze_key = 0x1234;
    rc.maze_seed = (uint32_t)i;
    rc.maze_w = rc.maze_h = 16;
    pchie_neml_recorder_free(&r);
    return rc;
}
static void hex_bytes(const uint8_t *p, size_t n, char *out, size_t cap) {
    pchie_buf b;
    pchie_buf_init(&b);
    pchie_neml_hex_of(p, n, &b);
    size_t k = b.len < cap - 1 ? b.len : cap - 1;
    if (k && b.data) memcpy(out, b.data, k);
    if (cap) out[k] = 0;
    pchie_buf_free(&b);
}
typedef struct {
    bool ok;
    pchie_maze_result res;
    char world[65], head[65];
} Run;
static void run_free(Run *r) { pchie_maze_result_free(&r->res); }
static Run run_maze(uint64_t seed, const pchie_neml_config *cfg, bool record_unit, const pchie_neml_snapshot *mem) {
    pchie_headless_maze m;
    if (!pchie_hm_init(&m, seed, 16, 16)) abort();
    m.search_budget = 16;
    if (cfg) pchie_hm_set_neml_config(&m, cfg);
    pchie_hm_set_neml_record_unit(&m, record_unit);
    if (mem) pchie_hm_set_memory(&m, mem);
    pchie_hash_chain ch;
    pchie_chain_init_sha256(&ch);
    pchie_chain_reset(&ch, NULL);
    Run r;
    memset(&r, 0, sizeof r);
    pchie_maze_result_init(&r.res);
    r.ok = pchie_hm_run_unit(&m, "", &ch, &r.res);
    if (r.res.has_h_world_sha) hex_bytes(r.res.h_world_sha, 32, r.world, sizeof r.world);
    uint8_t hd[32];
    const size_t hn = pchie_chain_head(&ch, hd);
    hex_bytes(hd, hn, r.head, sizeof r.head);
    pchie_hm_free(&m);
    pchie_chain_destroy(&ch);
    return r;
}
typedef struct {
    bool real;
    pchie_g4_tokenizer *tk;
} ntok_ctx;
static size_t ntok_fn(void *ctx, const char *s, size_t n) {
    ntok_ctx *c = (ntok_ctx *)ctx;
    if (c->real && c->tk) {
        pchie_ids ids;
        pchie_ids_init(&ids);
        (void)pchie_g4_tok_encode(c->tk, s, n, false, &ids);
        const size_t r = ids.n;
        pchie_ids_free(&ids);
        return r;
    }
    return n / 2 + 1;
}
static bool file_exists(const char *p) { return access(p, F_OK) == 0; }
static uint64_t file_size_of(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 ? (uint64_t)st.st_size : 0;
}
static bool put_bytes(const char *p, const uint8_t *b, size_t n) {
    FILE *f = fopen(p, "wb");
    if (!f) return false;
    const bool ok = fwrite(b, 1, n, f) == n;
    fclose(f);
    return ok;
}
static bool put_str(const char *p, const char *t) { return put_bytes(p, (const uint8_t *)t, strlen(t)); }
static bool bytes_eq(const char *p, const uint8_t *b, size_t n) {
    pchie_buf t;
    pchie_buf_init(&t);
    const bool ok = pchie_neml_read_file(p, &t) && t.len == n && (n == 0 || memcmp(t.data, b, n) == 0);
    pchie_buf_free(&t);
    return ok;
}
static bool str_eq_file(const char *p, const char *s) { return bytes_eq(p, (const uint8_t *)s, strlen(s)); }
static uint32_t add_rec(const pchie_neml_config *c, int i, char *e, size_t ecap) {
    pchie_neml_recorder r;
    pchie_neml_recorder_init(&r);
    pchie_neml_recorder_event(&r, PCHIE_NEML_DEAD_END, i, 255, i, 0, "t", PCHIE_NEML_DIR_N);
    char note[32];
    snprintf(note, sizeof note, "j%d", i);
    pchie_neml_receipt_info info;
    pchie_neml_receipt_info_init(&info);
    const uint32_t id = pchie_neml_write_receipt(c, &r, 10 + i, false, note, &info, e, ecap);
    pchie_neml_recorder_free(&r);
    return id;
}
static bool starts_with(const char *s, size_t n, const char *p) {
    const size_t pn = strlen(p);
    return n >= pn && memcmp(s, p, pn) == 0;
}
static bool buf_find(const pchie_buf *b, const char *p) {
    const size_t pn = strlen(p);
    if (!b->data || b->len < pn) return false;
    for (size_t i = 0; i + pn <= b->len; ++i)
        if (memcmp(b->data + i, p, pn) == 0) return true;
    return false;
}
static bool note_eq(const char *src, size_t n, const char *want) {
    size_t k = 0;
    while (k < n && src[k]) ++k;
    return k == strlen(want) && memcmp(src, want, k) == 0;
}

typedef struct {
    pchie_neml_config c;
    uint32_t got;
    char err[512];
} writer_arg;
static void *writer_fn(void *p) {
    writer_arg *a = (writer_arg *)p;
    pchie_neml_recorder rr;
    pchie_neml_recorder_init(&rr);
    pchie_neml_receipt_info info;
    pchie_neml_receipt_info_init(&info);
    a->got = pchie_neml_write_receipt(&a->c, &rr, 1, false, "w", &info, a->err, sizeof a->err);
    pchie_neml_recorder_free(&rr);
    return NULL;
}
typedef struct {
    pchie_neml_config c;
    int ok;
} thr_arg;
static void *thr_fn(void *p) {
    thr_arg *a = (thr_arg *)p;
    for (int i = 0; i < 10; ++i) {
        pchie_neml_recorder rr;
        pchie_neml_recorder_init(&rr);
        pchie_neml_receipt_info info;
        pchie_neml_receipt_info_init(&info);
        if (pchie_neml_write_receipt(&a->c, &rr, i, false, "t", &info, NULL, 0) != 0) a->ok++;
        pchie_neml_recorder_free(&rr);
    }
    return NULL;
}

int main(void) {
    pchie_gguf gf;
    pchie_g4_tokenizer tk;
    pchie_gguf_init(&gf);
    pchie_g4_tok_init(&tk);
    bool real_tok = false;
    {
        char path[4096];
        pchie_err err;
        err.msg[0] = 0;
        if (pchie_resolve_model_path(path, sizeof path, &err) && pchie_gguf_open(&gf, path, &err) &&
            pchie_g4_tok_load(&tk, &gf, &err))
            real_tok = true;
    }
    ntok_ctx nctx = {.real = real_tok, .tk = &tk};
    printf("[NEML] token counter: %s\n", real_tok ? "Little Nemo's real tokenizer" : "stand-in (model file not found)");

    check(sizeof(pchie_neml_event) == 32 && sizeof(pchie_neml_receipt) == 256 && sizeof(pchie_neml_ring_header) == 32,
          "layout: event 32 B, receipt 256 B, header 32 B");

    const char *keep[] = {"PCHIE_NEML", "PCHIE_NEML_REASON", "PCHIE_NEML_CHAT_WRITEBACK"};
    char saved[3][256];
    int have_saved[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const char *v = getenv(keep[i]);
        if (v) {
            snprintf(saved[i], sizeof saved[i], "%s", v);
            have_saved[i] = 1;
        }
        set_env(keep[i], NULL);
    }
    {
        pchie_neml_config d;
        pchie_neml_config_from_env(&d);
        check(d.record && d.memory_prior && !d.chat_writeback, "default: recording ON, memory prior ON, chat write-back OFF");
        set_env("PCHIE_NEML", "0");
        set_env("PCHIE_NEML_REASON", "off");
        pchie_neml_config o;
        pchie_neml_config_from_env(&o);
        check(!o.record && !o.memory_prior, "disable: PCHIE_NEML=0 and PCHIE_NEML_REASON=off turn both off");
        set_env("PCHIE_NEML", NULL);
        set_env("PCHIE_NEML_REASON", NULL);
        pchie_neml_config f;
        pchie_neml_config_init(&f);
        char a0[] = "x", a1[] = "--neml", a2[] = "off", a3[] = "--neml-reason", a4[] = "off", a5[] = "--neml-chat-writeback",
             a6[] = "maybe";
        char *av[] = {a0, a1, a2, a3, a4, a5, a6};
        const int n1 = pchie_neml_parse_flag(7, av, 1, &f), n2 = pchie_neml_parse_flag(7, av, 3, &f),
                  n3 = pchie_neml_parse_flag(7, av, 5, &f);
        check(n1 == 2 && n2 == 2 && n3 == -1 && !f.record && !f.memory_prior,
              "disable: --neml off / --neml-reason off; a bad value is refused");
        char dd[4096];
        pchie_neml_default_dir(dd, sizeof dd);
        check(dd[0] && !strstr(dd, "bolt-pch-ie"), "ledger folder: user data folder, outside the repository");
    }
    for (int i = 0; i < 3; ++i) set_env(keep[i], have_saved[i] ? saved[i] : NULL);

    const pchie_neml_config rec_cfg = cfg_in("record");
    pchie_neml_config off_cfg = cfg_in("off");
    off_cfg.record = false;
    Run base = run_maze(1, &off_cfg, true, NULL);
    Run rec = run_maze(1, &rec_cfg, true, NULL);
    check(base.res.n_actions == rec.res.n_actions &&
              memcmp(base.res.actions, rec.res.actions, rec.res.n_actions * sizeof(int32_t)) == 0 &&
              strcmp(base.world, rec.world) == 0 && strcmp(base.head, rec.head) == 0,
          "recording only: actions, H_world and chain head identical with recording on and off");
    char rec_ring[PCHIE_NEML_PATH_MAX], off_ring[PCHIE_NEML_PATH_MAX];
    pchie_neml_ring_path(&rec_cfg, rec_ring, sizeof rec_ring);
    pchie_neml_ring_path(&off_cfg, off_ring, sizeof off_ring);
    check(rec.res.neml_receipt_id == 1 && file_size_of(rec_ring) == PCHIE_NEML_RING_BYTES,
          "default on: one receipt written at teardown (4128-byte ring)");
    check(!file_exists(off_ring) && base.res.neml_receipt_id == 0, "disable: recording off writes no file");
    {
        pchie_neml_ring r;
        char e[512];
        e[0] = 0;
        const bool ld = pchie_neml_load_ring(&rec_cfg, &r, e, sizeof e, NULL);
        pchie_neml_receipt runs[PCHIE_NEML_CAP];
        const size_t n = pchie_neml_ring_ordered(&r, runs);
        pchie_headless_maze keym;
        if (!pchie_hm_init(&keym, 1, 16, 16)) abort();
        const uint64_t key = pchie_hm_maze_key(&keym);
        pchie_hm_free(&keym);
        const bool shape = ld && n == 1 && runs[0].total_steps == rec.res.n_actions && runs[0].maze_key == key &&
                           runs[0].maze_w == 16;
        check(shape, "receipt: steps, maze identity and size match the run");
        int pivots = 0, exits = 0;
        for (int i = 0; i < 6; ++i) {
            pivots += runs[0].key_events[i].event_type == PCHIE_NEML_FORK_PIVOT;
            exits += runs[0].key_events[i].event_type == PCHIE_NEML_EXIT_FOUND;
        }
        check(rec.res.reached_exit == (exits == 1) && runs[0].exit_reached == (uint8_t)rec.res.reached_exit,
              "ExitFound fires exactly when the exit is reached");
        check(runs[0].mcts_forks_triggered == (uint16_t)rec.res.neml_forks && rec.res.neml_forks < (int)rec.res.n_actions,
              "forks: counts ForkPivot events only, not every decision");
        printf("[NEML] seed 1 unit run: steps=%zu events=%zu forks=%d dead_ends=%d exit=%d\n", rec.res.n_actions,
               rec.res.neml_events, rec.res.neml_forks, rec.res.neml_dead_ends, (int)rec.res.reached_exit);
    }
    {
        pchie_neml_recorder r;
        pchie_neml_recorder_init(&r);
        pchie_neml_recorder_event(&r, PCHIE_NEML_FORK_PIVOT, 1, 128, 0, 0, "p", PCHIE_NEML_DIR_E);
        pchie_neml_recorder_event(&r, PCHIE_NEML_DEAD_END, 2, 255, 0, 0, "d", PCHIE_NEML_DIR_N);
        pchie_neml_recorder_event(&r, PCHIE_NEML_VISUAL_RECOVERY, 3, 255, 1, 0, "v", PCHIE_NEML_DIR_NONE);
        check(r.forks == 1 && r.dead_ends == 1, "forks: one pivot among three events counts as one fork");
        pchie_neml_recorder_free(&r);
    }

    {
        pchie_neml_ring ring;
        pchie_neml_ring_clear(&ring);
        for (int i = 0; i < 20; ++i) pchie_neml_ring_append(&ring, mk(i, i % 3 != 0, 7));
        pchie_neml_receipt ord[PCHIE_NEML_CAP];
        const size_t n = pchie_neml_ring_ordered(&ring, ord);
        check(ring.h.total_written == 20 && n == 16 && ord[0].run_id == 5 && ord[15].run_id == 20,
              "ring wrap: 20 appended, newest 16 kept (run ids 5..20, oldest first)");
        pchie_neml_ring back;
        uint8_t bytes[PCHIE_NEML_RING_BYTES], bytes2[PCHIE_NEML_RING_BYTES];
        pchie_neml_ring_bytes(&ring, bytes);
        check(pchie_neml_ring_parse(&back, bytes, sizeof bytes) && (pchie_neml_ring_bytes(&back, bytes2), memcmp(bytes, bytes2, sizeof bytes) == 0),
              "round trip: parse(bytes) is byte-identical");
        uint8_t v1[PCHIE_NEML_RING_BYTES];
        memset(v1, 0, sizeof v1);
        memcpy(v1, "NEML0001", 8);
        const uint32_t tw = 2, cap = 16;
        memcpy(v1 + 8, &tw, 4);
        memcpy(v1 + 12, &cap, 4);
        pchie_neml_v1_receipt o;
        memset(&o, 0, sizeof o);
        o.run_id = 1;
        o.total_steps = 30;
        o.exit_reached = 0;
        for (int i = 0; i < 6; ++i) o.key_events[i].event_type = PCHIE_NEML_NO_EVENT;
        snprintf(o.cortana_note, sizeof o.cortana_note, "old note");
        memcpy(v1 + 32, &o, sizeof o);
        pchie_neml_ring old;
        pchie_neml_receipt oord[PCHIE_NEML_CAP];
        const bool pok = pchie_neml_ring_parse(&old, v1, sizeof v1);
        const size_t on = pchie_neml_ring_ordered(&old, oord);
        check(pok && on == 2 && oord[0].total_steps == 30 && note_eq(oord[0].note, sizeof oord[0].note, "old note"),
              "older ledgers: a v1 file still loads");
    }

    {
        pchie_neml_ring ring;
        pchie_neml_ring_clear(&ring);
        for (int i = 0; i < 16; ++i) pchie_neml_ring_append(&ring, mk(i, i % 3 != 0, 7));
        size_t nt = 0;
        char notespace[16][64];
        const char *notes[16];
        for (int i = 0; i < 16; ++i) {
            memset(notespace[i], 'n', 63);
            notespace[i][63] = 0;
            notes[i] = notespace[i];
        }
        pchie_neml_receipt ord[PCHIE_NEML_CAP];
        const size_t n = pchie_neml_ring_ordered(&ring, ord);
        pchie_buf d;
        pchie_buf_init(&d);
        (void)pchie_neml_digest(ord, n, pchie_neml_ring_total(&ring), ntok_fn, &nctx, 384, &d, &nt, notes, 16);
        check(nt <= 384 && ntok_fn(&nctx, d.data ? (const char *)d.data : "", d.len) == nt,
              "token cap: a full ring plus 16 chat notes stays <= 384 tokens");
        printf("[NEML] full block: %zu tokens\n", nt);
        check(starts_with(d.data ? (const char *)d.data : "", d.len, "[SYSTEM: EPISODIC MEMORY LEDGER]") && buf_find(&d, "[/SYSTEM]"),
              "block: header and footer");
        check(buf_find(&d, "#16 ") && !buf_find(&d, "#1 "), "token cap: oldest lines go first");
        pchie_neml_ring small;
        pchie_neml_ring_clear(&small);
        pchie_neml_ring_append(&small, mk(0, false, 2));
        pchie_neml_ring_append(&small, mk(1, true, 2));
        size_t ns = 0;
        pchie_neml_receipt sord[PCHIE_NEML_CAP];
        const size_t sn = pchie_neml_ring_ordered(&small, sord);
        pchie_buf ds;
        pchie_buf_init(&ds);
        (void)pchie_neml_digest(sord, sn, 2, ntok_fn, &nctx, 384, &ds, &ns, NULL, 0);
        check(buf_find(&ds, "#1 MISS") && buf_find(&ds, "#2 EXIT"), "honest misses: a MISS is kept and shown like an exit");
        check(buf_find(&ds, "misses=1"), "honest misses: counted in the lifetime line");
        size_t tiny = 0;
        pchie_buf drop;
        pchie_buf_init(&drop);
        (void)pchie_neml_digest(ord, n, 16, ntok_fn, &nctx, 200, &drop, &tiny, NULL, 0);
        check(tiny <= 200, "token cap: a tight cap (200) drops lines and still fits");
        pchie_buf_free(&d);
        pchie_buf_free(&ds);
        pchie_buf_free(&drop);
    }

    {
        pchie_neml_config c = cfg_in("chat");
        char err[512];
        err[0] = 0;
        char cp[PCHIE_NEML_PATH_MAX];
        pchie_neml_chat_path(&c, cp, sizeof cp);
        check(!pchie_neml_chat_writeback(&c, "hello", err, sizeof err) && !file_exists(cp),
              "chat write-back: OFF by default, nothing written");
        c.chat_writeback = true;
        char longn[101];
        memset(longn, 'x', 100);
        longn[100] = 0;
        check(pchie_neml_chat_writeback(&c, longn, err, sizeof err), "chat write-back: when enabled, writes one note");
        char **notes = NULL;
        size_t nn = 0;
        const bool lok = pchie_neml_load_chat_notes(&c, &notes, &nn, err, sizeof err);
        check(lok && nn == 1 && notes && strlen(notes[0]) == 63, "chat write-back: a note is at most 64 bytes");
        pchie_neml_chat_notes_free(notes, nn);
        size_t nt = 0;
        pchie_buf blk;
        pchie_buf_init(&blk);
        char berr[512];
        berr[0] = 0;
        (void)pchie_neml_memory_block(&c, ntok_fn, &nctx, 384, &blk, &nt, berr, sizeof berr);
        check(buf_find(&blk, "Notes from past chats") && nt <= 384, "memory_block(): reads the ledger and notes under the cap");
        pchie_buf_free(&blk);
    }

    {
        pchie_neml_ring ring;
        pchie_neml_ring_clear(&ring);
        for (int i = 0; i < 5; ++i) pchie_neml_ring_append(&ring, mk(i, i % 2 == 0, 4));
        uint8_t bytes[PCHIE_NEML_RING_BYTES];
        pchie_neml_ring_bytes(&ring, bytes);
        pchie_neml_snapshot a, b;
        pchie_neml_snapshot_from_bytes(&a, bytes, sizeof bytes);
        pchie_neml_snapshot_from_bytes(&b, bytes, sizeof bytes);
        const pchie_neml_junction ja = pchie_neml_junction_at(&a, 0x1234, 0, 0), jb = pchie_neml_junction_at(&b, 0x1234, 0, 0);
        bool oa[8], ob[8];
        const size_t na = pchie_neml_query_recent_outcomes(&a, 0x1234, 3, oa, 8);
        const size_t nb = pchie_neml_query_recent_outcomes(&b, 0x1234, 3, ob, 8);
        check(memcmp(a.sha256, b.sha256, 32) == 0 && memcmp(ja.dead_ends, jb.dead_ends, sizeof ja.dead_ends) == 0 &&
                  memcmp(ja.pivots, jb.pivots, sizeof ja.pivots) == 0 &&
                  pchie_neml_query_events(&a, 0x1234, PCHIE_NEML_NO_EVENT, false, 0, 0, NULL, 0) ==
                      pchie_neml_query_events(&b, 0x1234, PCHIE_NEML_NO_EVENT, false, 0, 0, NULL, 0) &&
                  na == nb && memcmp(oa, ob, na) == 0,
              "query determinism: same bytes, same answers");
        check(pchie_neml_query_events(&a, 0x9999, PCHIE_NEML_NO_EVENT, false, 0, 0, NULL, 0) == 0 &&
                  pchie_neml_query_runs_for(&a, 0x1234, 2, NULL, 0) == 1,
              "query: filters by maze and seed");
        check(ja.dead_ends[PCHIE_NEML_DIR_N] == 5, "query: dead ends per direction at a junction");
        const pchie_neml_config c = cfg_in("snap");
        (void)mkdir_p(c.dir);
        char rp[PCHIE_NEML_PATH_MAX];
        pchie_neml_ring_path(&c, rp, sizeof rp);
        (void)pchie_neml_write_file_atomic(rp, bytes, sizeof bytes);
        pchie_neml_snapshot s1, s2;
        pchie_neml_snapshot_take(&s1, &c);
        pchie_neml_recorder rr;
        pchie_neml_recorder_init(&rr);
        pchie_neml_receipt_info info;
        pchie_neml_receipt_info_init(&info);
        (void)pchie_neml_write_receipt(&c, &rr, 3, false, "later", &info, NULL, 0);
        pchie_neml_recorder_free(&rr);
        pchie_neml_snapshot_take(&s2, &c);
        check(memcmp(s1.sha256, a.sha256, 32) == 0 && s1.n_runs == 5 && s2.n_runs == 6 && memcmp(s2.sha256, s1.sha256, 32) != 0,
              "snapshot: fixed at run start; later writes do not change it");
    }

    {
        pchie_puct_edge e[2];
        e[0] = pchie_puct_edge_make((int32_t)PCHIE_ACT_NORTH, 1u << 19);
        e[1] = pchie_puct_edge_make((int32_t)PCHIE_ACT_EAST, 1u << 19);
        const int32_t before = pchie_neml_top_prior_token(e, 2);
        pchie_neml_junction j;
        memset(&j, 0, sizeof j);
        j.dead_ends[PCHIE_NEML_DIR_N] = 1;
        pchie_puct_edge e2[2] = {e[0], e[1]};
        const bool changed = pchie_neml_apply_memory_prior(e2, 2, &j, pchie_neml_dir_of_action);
        const int32_t after = pchie_neml_top_prior_token(e2, 2);
        check(before == (int32_t)PCHIE_ACT_NORTH && changed && after == (int32_t)PCHIE_ACT_EAST &&
                  e2[0].prior_q20 + e2[1].prior_q20 == e[0].prior_q20 + e[1].prior_q20,
              "memory prior: a dead end north at this junction makes east the top choice (total kept)");
        pchie_neml_junction none;
        memset(&none, 0, sizeof none);
        pchie_puct_edge e3[2] = {e[0], e[1]};
        check(!pchie_neml_apply_memory_prior(e3, 2, &none, pchie_neml_dir_of_action) && e3[0].prior_q20 == e[0].prior_q20,
              "memory prior: nothing remembered, nothing changes");
    }
    {
        pchie_neml_config quiet = cfg_in("prior");
        quiet.record = false;
        Run plain = run_maze(1, &quiet, false, NULL);
        pchie_maze w;
        pchie_maze_init(&w);
        if (!pchie_maze_generate(&w, 1, 16, 16)) abort();
        int jx = -1, jy = -1, jstep = -1;
        uint8_t jd = PCHIE_NEML_DIR_NONE;
        for (size_t i = 0; i < plain.res.n_actions && jstep < 0; ++i) {
            const uint8_t d = pchie_neml_dir_of_action(plain.res.actions[i]);
            if (d != PCHIE_NEML_DIR_NONE && pchie_neml_open_moves(&w) >= 3) {
                jx = w.x;
                jy = w.y;
                jd = d;
                jstep = (int)i;
            }
            (void)pchie_maze_apply(&w, (pchie_action)plain.res.actions[i]);
        }
        pchie_maze_free(&w);
        check(jstep >= 0, "memory prior: the seed 1 run passes a junction");
        if (jstep >= 0) {
            pchie_neml_recorder r;
            pchie_neml_recorder_init(&r);
            for (int k = 0; k < 5; ++k)
                pchie_neml_recorder_event(&r, PCHIE_NEML_DEAD_END, 10 + k, 255, jx, jy, "dead_end_branch", jd);
            pchie_neml_receipt rc = pchie_neml_recorder_finish(&r, 1700000000u, 40, false, "remembered dead end");
            pchie_neml_recorder_free(&r);
            pchie_headless_maze keym;
            if (!pchie_hm_init(&keym, 1, 16, 16)) abort();
            rc.maze_key = pchie_hm_maze_key(&keym);
            pchie_hm_free(&keym);
            pchie_neml_ring ring;
            pchie_neml_ring_clear(&ring);
            pchie_neml_ring_append(&ring, rc);
            uint8_t rb[PCHIE_NEML_RING_BYTES];
            pchie_neml_ring_bytes(&ring, rb);
            pchie_neml_snapshot snap;
            pchie_neml_snapshot_from_bytes(&snap, rb, sizeof rb);
            Run m1 = run_maze(1, &quiet, false, &snap);
            Run m2 = run_maze(1, &quiet, false, &snap);
            pchie_neml_ring other;
            pchie_neml_ring_clear(&other);
            pchie_neml_receipt rc2 = rc;
            rc2.maze_key ^= 1;
            pchie_neml_ring_append(&other, rc2);
            uint8_t ob[PCHIE_NEML_RING_BYTES];
            pchie_neml_ring_bytes(&other, ob);
            pchie_neml_snapshot snap_other;
            pchie_neml_snapshot_from_bytes(&snap_other, ob, sizeof ob);
            Run m3 = run_maze(1, &quiet, false, &snap_other);
            printf("[NEML] junction (%d,%d) step %d dir %s: plain steps=%zu, with memory steps=%zu nudges=%d\n", jx, jy,
                   jstep, pchie_neml_dir_name(jd), plain.res.n_actions, m1.res.n_actions, m1.res.neml_memory_nudges);
            const bool flipped = m1.res.n_actions > (size_t)jstep &&
                                 memcmp(plain.res.actions, m1.res.actions, (size_t)jstep * sizeof(int32_t)) == 0 &&
                                 m1.res.actions[(size_t)jstep] != plain.res.actions[(size_t)jstep];
            check(m1.res.neml_memory_nudges > 0 && flipped,
                  "memory prior: a remembered dead end at the junction changes the choice there");
            check(m1.res.n_actions == m2.res.n_actions &&
                      memcmp(m1.res.actions, m2.res.actions, m1.res.n_actions * sizeof(int32_t)) == 0 &&
                      strcmp(m1.head, m2.head) == 0 && strcmp(m1.world, m2.world) == 0,
                  "memory prior: same snapshot, same run (reproducible)");
            check(strcmp(m1.head, plain.head) != 0 && m1.res.has_neml_snapshot_sha &&
                      memcmp(m1.res.neml_snapshot_sha, snap.sha256, 32) == 0,
                  "provenance: the snapshot hash is in the run's chain");
            check(m3.res.n_actions == plain.res.n_actions &&
                      memcmp(m3.res.actions, plain.res.actions, plain.res.n_actions * sizeof(int32_t)) == 0 &&
                      m3.res.neml_memory_nudges == 0,
                  "memory prior: memory of another maze changes nothing here");
            run_free(&m1);
            run_free(&m2);
            run_free(&m3);
        }
        run_free(&plain);
    }

    {
        pchie_neml_config c = cfg_in("journal");
        char e[1024];
        e[0] = 0;
        bool all = true;
        for (int i = 0; i < 20; ++i) all = all && add_rec(&c, i, e, sizeof e) == (uint32_t)(i + 1);
        pchie_neml_ring r;
        pchie_neml_loaded ld;
        pchie_neml_loaded_init(&ld);
        check(all && pchie_neml_load_ring(&c, &r, e, sizeof e, &ld) && pchie_neml_ring_total(&r) == 20 && ld.has_journal &&
                  ld.records == 21 && !ld.pending,
              "journal: 20 saves give a starting record plus 20 chained records");
        char ring_p[PCHIE_NEML_PATH_MAX], jp[PCHIE_NEML_PATH_MAX];
        pchie_neml_ring_path(&c, ring_p, sizeof ring_p);
        pchie_neml_ring_journal_path(&c, jp, sizeof jp);
        pchie_buf good_ring, good_jbuf;
        pchie_buf_init(&good_ring);
        pchie_buf_init(&good_jbuf);
        (void)pchie_neml_read_file(ring_p, &good_ring);
        (void)pchie_neml_read_file(jp, &good_jbuf);
        char *good_j = (char *)malloc(good_jbuf.len + 1);
        if (!good_j) abort();
        if (good_jbuf.len) memcpy(good_j, good_jbuf.data, good_jbuf.len);
        good_j[good_jbuf.len] = 0;

        uint8_t *t = (uint8_t *)malloc(good_ring.len);
        if (!t) abort();
        memcpy(t, good_ring.data, good_ring.len);
        t[32 + 3 * 256 + 230] ^= 1;
        (void)put_bytes(ring_p, t, good_ring.len);
        check(!pchie_neml_load_ring(&c, &r, e, sizeof e, NULL) && strstr(e, "does not match its journal") &&
                  pchie_neml_ring_total(&r) == 0,
              "tamper: an edited ring is refused, and the loaded ring is empty, not the edit");
        check(add_rec(&c, 99, e, sizeof e) == 0 && bytes_eq(ring_p, t, good_ring.len) && str_eq_file(jp, good_j),
              "tamper: a save refuses and changes neither file");
        pchie_neml_snapshot ts;
        pchie_neml_snapshot_take(&ts, &c);
        check(!ts.ok && ts.why && ts.why[0] && ts.n_runs == 0,
              "tamper: a snapshot reports the refusal (ok=false, why) instead of an empty memory");
        size_t bt = 0;
        char berr[512];
        berr[0] = 0;
        pchie_buf blk;
        pchie_buf_init(&blk);
        (void)pchie_neml_memory_block(&c, ntok_fn, &nctx, 384, &blk, &bt, berr, sizeof berr);
        check(blk.len == 0 && berr[0], "tamper: memory_block() refuses with a reason instead of an empty block");
        pchie_buf_free(&blk);
        (void)put_bytes(ring_p, good_ring.data, good_ring.len);
        check(pchie_neml_load_ring(&c, &r, e, sizeof e, NULL) && pchie_neml_ring_total(&r) == 20,
              "tamper: putting the byte back loads again");

        {
            char *j = (char *)malloc(good_jbuf.len + 1);
            if (!j) abort();
            memcpy(j, good_j, good_jbuf.len + 1);
            const char *hit = strstr(j, "|R|");
            const size_t at = (size_t)(hit - j) + 3 + 64 + 1 + 100;
            j[at] = j[at] == 'a' ? 'b' : 'a';
            (void)put_str(jp, j);
            check(!pchie_neml_load_ring(&c, &r, e, sizeof e, NULL) && strstr(e, "hash does not match"),
                  "tamper: an edited journal record is refused");
            memcpy(j, good_j, good_jbuf.len + 1);
            const char *l1 = strchr(j, '\n') + 1, *l2 = strchr(l1, '\n') + 1;
            memmove((char *)l1, l2, strlen(l2) + 1);
            (void)put_str(jp, j);
            check(!pchie_neml_load_ring(&c, &r, e, sizeof e, NULL), "tamper: a removed journal record is refused");
            (void)put_str(jp, good_j);
            free(j);
        }
        char away[PCHIE_NEML_PATH_MAX + 8];
        snprintf(away, sizeof away, "%s.away", jp);
        (void)rename(jp, away);
        check(!pchie_neml_load_ring(&c, &r, e, sizeof e, NULL) && strstr(e, "journal"),
              "tamper: a journaled ring without its journal is refused");
        (void)rename(away, jp);
        snprintf(away, sizeof away, "%s.away", ring_p);
        (void)rename(ring_p, away);
        check(!pchie_neml_load_ring(&c, &r, e, sizeof e, NULL), "tamper: a journal without its ring is refused");
        (void)rename(away, ring_p);

        pchie_buf tornb;
        pchie_buf_init(&tornb);
        (void)pchie_buf_append_str(&tornb, good_j);
        (void)pchie_buf_append_str(&tornb, "NEJ1|21|R|");
        (void)pchie_buf_append(&tornb, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 40);
        (void)put_bytes(jp, tornb.data, tornb.len);
        check(!pchie_neml_load_ring(&c, &r, e, sizeof e, NULL) && strstr(e, "torn"), "torn line: refused, with the repair named");
        size_t removed = 0;
        char bak[PCHIE_NEML_PATH_MAX], why[512];
        bak[0] = why[0] = 0;
        pchie_neml_save_file sf;
        pchie_neml_ring_save(&c, &sf);
        check(pchie_neml_journal_repair_tail(&sf, &removed, bak, sizeof bak, why, sizeof why) && removed == 50 &&
                  str_eq_file(jp, good_j) && file_exists(bak) && bytes_eq(bak, tornb.data, tornb.len),
              "torn line: repair cuts exactly the partial line and keeps a full backup");
        check(pchie_neml_load_ring(&c, &r, e, sizeof e, NULL) && pchie_neml_ring_total(&r) == 20,
              "torn line: the ledger loads after the repair");
        check(!pchie_neml_journal_repair_tail(&sf, &removed, bak, sizeof bak, why, sizeof why) && removed == 0,
              "repair: nothing torn, nothing changed");
        {
            char *j = (char *)malloc(good_jbuf.len + 16);
            if (!j) abort();
            memcpy(j, good_j, good_jbuf.len + 1);
            char *hit = strstr(j, "|R|");
            hit[3] = hit[3] == '0' ? '1' : '0';
            strcat(j, "NEJ1|2");
            (void)put_str(jp, j);
            check(!pchie_neml_journal_repair_tail(&sf, &removed, bak, sizeof bak, why, sizeof why) && str_eq_file(jp, j),
                  "repair: refuses when a complete record is bad, and leaves the file alone");
            pchie_buf gbg;
            pchie_buf_init(&gbg);
            (void)pchie_buf_append_str(&gbg, good_j);
            (void)pchie_buf_append_str(&gbg, "garbage");
            (void)put_bytes(jp, gbg.data, gbg.len);
            check(!pchie_neml_journal_repair_tail(&sf, &removed, bak, sizeof bak, why, sizeof why) &&
                      bytes_eq(jp, gbg.data, gbg.len),
                  "repair: refuses a tail that cannot be the start of a record");
            pchie_buf_free(&gbg);
            (void)put_str(jp, good_j);
            free(j);
        }
        pchie_buf_free(&tornb);

        {
            pchie_neml_config c2 = cfg_in("journal-pending");
            for (int i = 0; i < 3; ++i) (void)add_rec(&c2, i, NULL, 0);
            char r2[PCHIE_NEML_PATH_MAX];
            pchie_neml_ring_path(&c2, r2, sizeof r2);
            pchie_buf ring3;
            pchie_buf_init(&ring3);
            (void)pchie_neml_read_file(r2, &ring3);
            (void)add_rec(&c2, 3, NULL, 0);
            (void)put_bytes(r2, ring3.data, ring3.len);
            pchie_neml_ring p;
            pchie_neml_loaded pl;
            pchie_neml_loaded_init(&pl);
            check(pchie_neml_load_ring(&c2, &p, e, sizeof e, &pl) && pl.pending && pchie_neml_ring_total(&p) == 4,
                  "interrupted save: the journal's extra record is used");
            check(add_rec(&c2, 4, e, sizeof e) == 5 && pchie_neml_load_ring(&c2, &p, e, sizeof e, &pl) && !pl.pending &&
                      pchie_neml_ring_total(&p) == 5,
                  "interrupted save: the next save completes it");
            (void)put_bytes(r2, ring3.data, ring3.len);
            check(!pchie_neml_load_ring(&c2, &p, e, sizeof e, NULL), "interrupted save: a ring two records behind is refused");
            pchie_neml_loaded_free(&pl);
            pchie_buf_free(&ring3);
        }

        {
            pchie_neml_config c3 = cfg_in("journal-legacy");
            (void)mkdir_p(c3.dir);
            pchie_neml_ring old;
            pchie_neml_ring_clear(&old);
            for (int i = 0; i < 5; ++i) pchie_neml_ring_append(&old, mk(i, true, 3));
            uint8_t ob[PCHIE_NEML_RING_BYTES];
            pchie_neml_ring_bytes(&old, ob);
            char r3[PCHIE_NEML_PATH_MAX], j3[PCHIE_NEML_PATH_MAX];
            pchie_neml_ring_path(&c3, r3, sizeof r3);
            pchie_neml_ring_journal_path(&c3, j3, sizeof j3);
            (void)put_bytes(r3, ob, sizeof ob);
            pchie_neml_ring p;
            pchie_neml_loaded pl;
            pchie_neml_loaded_init(&pl);
            check(pchie_neml_load_ring(&c3, &p, e, sizeof e, &pl) && !pl.has_journal && pchie_neml_ring_total(&p) == 5,
                  "older ledger: loads without a journal");
            check(add_rec(&c3, 5, e, sizeof e) == 6, "older ledger: the next save works");
            pchie_buf jb;
            pchie_buf_init(&jb);
            (void)pchie_neml_read_file(j3, &jb);
            pchie_buf hx;
            pchie_buf_init(&hx);
            pchie_neml_hex_of(ob, sizeof ob, &hx);
            char prefix[64 + 16];
            snprintf(prefix, sizeof prefix, "NEJ1|0|G|%s|", pchie_neml_zero_sha());
            pchie_buf want;
            pchie_buf_init(&want);
            pchie_buf_append(&want, prefix, strlen(prefix));
            pchie_buf_append(&want, hx.data, hx.len);
            pchie_buf_append(&want, "|", 1);
            check(jb.len >= want.len && memcmp(jb.data, want.data, want.len) == 0,
                  "older ledger: its bytes are the journal's starting record");
            pchie_buf_free(&jb);
            pchie_buf_free(&hx);
            pchie_buf_free(&want);
            uint8_t bad[100];
            memset(bad, 7, sizeof bad);
            pchie_neml_config c4 = cfg_in("journal-garbage");
            (void)mkdir_p(c4.dir);
            char r4[PCHIE_NEML_PATH_MAX], j4[PCHIE_NEML_PATH_MAX];
            pchie_neml_ring_path(&c4, r4, sizeof r4);
            pchie_neml_ring_journal_path(&c4, j4, sizeof j4);
            (void)put_bytes(r4, bad, sizeof bad);
            check(!pchie_neml_load_ring(&c4, &p, e, sizeof e, NULL) && add_rec(&c4, 0, e, sizeof e) == 0 &&
                      bytes_eq(r4, bad, sizeof bad) && !file_exists(j4),
                  "unreadable ledger: refused, never reset to empty");
            pchie_neml_loaded_free(&pl);
        }

        {
            pchie_neml_config cc = cfg_in("journal-chat");
            cc.chat_writeback = true;
            char err[512];
            err[0] = 0;
            bool ok = true;
            for (int i = 0; i < 18; ++i) {
                char note[32];
                snprintf(note, sizeof note, "note %d", i);
                ok = ok && pchie_neml_chat_writeback(&cc, note, err, sizeof err);
            }
            char **notes = NULL;
            size_t nn = 0;
            check(ok && pchie_neml_load_chat_notes(&cc, &notes, &nn, err, sizeof err) && nn == 16 && notes &&
                      strcmp(notes[0], "note 2") == 0 && strcmp(notes[15], "note 17") == 0,
                  "chat notes: 18 notes, newest 16 kept, journaled");
            pchie_neml_chat_notes_free(notes, nn);
            char cp[PCHIE_NEML_PATH_MAX];
            pchie_neml_chat_path(&cc, cp, sizeof cp);
            pchie_buf cb;
            pchie_buf_init(&cb);
            (void)pchie_neml_read_file(cp, &cb);
            if (cb.len > 20) cb.data[20] ^= 1;
            (void)put_bytes(cp, cb.data, cb.len);
            check(!pchie_neml_load_chat_notes(&cc, &notes, &nn, err, sizeof err) &&
                      !pchie_neml_chat_writeback(&cc, "more", err, sizeof err) && bytes_eq(cp, cb.data, cb.len),
                  "chat notes: an edited notes file is refused and never reset");
            pchie_buf_free(&cb);
            pchie_neml_config cl = cfg_in("journal-chat-legacy");
            cl.chat_writeback = true;
            (void)mkdir_p(cl.dir);
            char clp[PCHIE_NEML_PATH_MAX];
            pchie_neml_chat_path(&cl, clp, sizeof clp);
            uint8_t oldn[50];
            memset(oldn, 1, sizeof oldn);
            (void)put_bytes(clp, oldn, sizeof oldn);
            check(!pchie_neml_chat_writeback(&cl, "x", err, sizeof err) && bytes_eq(clp, oldn, sizeof oldn),
                  "chat notes: an unreadable older notes file is refused, not overwritten");
        }

        check(pchie_neml_load_ring(&c, &r, e, sizeof e, &ld) && ld.n_line_sha == 21 &&
                  memcmp(ld.line_sha[20], ld.head, 65) == 0,
              "journal: every record's hash is available for pinning");
        {
            char pend[PCHIE_NEML_PATH_MAX];
            snprintf(pend, sizeof pend, "/tmp/pchie-neml-test/journal-pending");
            rm_rf(pend);
        }
        pchie_neml_loaded_free(&ld);
        pchie_buf_free(&good_ring);
        pchie_buf_free(&good_jbuf);
        free(good_j);
        free(t);
    }

    {
        pchie_neml_ring ring;
        pchie_neml_ring_clear(&ring);
        pchie_neml_ring_set_total(&ring, ((uint64_t)1 << 32) - 2);
        for (int i = 0; i < 4; ++i) pchie_neml_ring_append(&ring, mk(i, false, 1));
        pchie_neml_ring back;
        uint8_t bytes[PCHIE_NEML_RING_BYTES], bytes2[PCHIE_NEML_RING_BYTES];
        pchie_neml_ring_bytes(&ring, bytes);
        pchie_neml_receipt ord[PCHIE_NEML_CAP];
        const size_t n = pchie_neml_ring_ordered(&ring, ord);
        check(pchie_neml_ring_total(&ring) == ((uint64_t)1 << 32) + 2 && n == 16 &&
                  pchie_neml_ring_parse(&back, bytes, sizeof bytes) && pchie_neml_ring_total(&back) == pchie_neml_ring_total(&ring) &&
                  ord[n ? n - 1 : 0].run_id == 2u,
              "counter: the lifetime count is 64-bit and survives a save");
        (void)bytes2;
    }

    /* Lock-section deviation: refuse immediately, no wait, no flock. */
    {
        pchie_neml_config c = cfg_in("lock");
        (void)mkdir_p(c.dir);
        {
            pchie_neml_writer a, b;
            const bool agot = pchie_neml_writer_acquire(&a, c.dir, "nemo_episodic.lock");
            const bool bgot = pchie_neml_writer_acquire(&b, c.dir, "nemo_episodic.lock");
            check(agot && a.held && !bgot && !b.held,
                  "lock: a second writer is refused immediately while the first holds the claim (no takeover, no wait)");
            char rp[PCHIE_NEML_PATH_MAX];
            pchie_neml_ring_path(&c, rp, sizeof rp);
            (void)put_str(rp, "x");
            writer_arg wa = {.c = c, .got = 7, .err = {0}};
            pthread_t th;
            (void)pthread_create(&th, NULL, writer_fn, &wa);
            (void)pthread_join(th, NULL);
            check(wa.got == 0 && strstr(wa.err, "busy"), "lock: a writer is refused (does not wait) while the claim is held");
            (void)unlink(rp);
            pchie_neml_writer_release(&a);
            wa.got = 7;
            wa.err[0] = 0;
            check(writer_fn(&wa) == NULL && wa.got == 1, "lock: a refused writer can save once the holder lets go");
        }
        {
            pchie_neml_writer a;
            (void)pchie_neml_writer_acquire(&a, c.dir, "nemo_episodic.lock");
            pchie_neml_snapshot busy;
            pchie_neml_snapshot_take(&busy, &c);
            check(busy.busy && !busy.ok && busy.n_runs == 0,
                  "lock: take() reports busy immediately; it never steals a live claim");
            pchie_neml_writer_release(&a);
        }
        {
            pchie_neml_config ct = cfg_in("lock-threads");
            pthread_t ths[6];
            thr_arg args[6];
            for (int t = 0; t < 6; ++t) {
                args[t].c = ct;
                args[t].ok = 0;
                (void)pthread_create(&ths[t], NULL, thr_fn, &args[t]);
            }
            for (int t = 0; t < 6; ++t) (void)pthread_join(ths[t], NULL);
            int sum = 0;
            for (int t = 0; t < 6; ++t) sum += args[t].ok;
            pchie_neml_ring r;
            pchie_neml_loaded ld;
            pchie_neml_loaded_init(&ld);
            char e[512];
            e[0] = 0;
            const bool lok = pchie_neml_load_ring(&ct, &r, e, sizeof e, &ld);
            check(sum > 0 && lok && pchie_neml_ring_total(&r) == (uint64_t)sum && ld.records == (uint64_t)sum + 1,
                  "threads: 6 x 10 saves, refused-not-waited: successful writes are chained, ledger consistent");
            pchie_neml_loaded_free(&ld);
        }
#ifndef _WIN32
        {
            pchie_neml_config cp = cfg_in("lock-procs");
            (void)mkdir_p(cp.dir);
            pid_t kids[4];
            for (int k = 0; k < 4; ++k) {
                const pid_t pid = fork();
                if (pid == 0) {
                    int n = 0, attempts = 0;
                    for (int i = 0; i < 10; ++i) {
                        pchie_neml_recorder rr;
                        pchie_neml_recorder_init(&rr);
                        pchie_neml_receipt_info info;
                        pchie_neml_receipt_info_init(&info);
                        char err[256];
                        err[0] = 0;
                        const uint32_t id = pchie_neml_write_receipt(&cp, &rr, i, false, "p", &info, err, sizeof err);
                        pchie_neml_recorder_free(&rr);
                        ++attempts;
                        if (id != 0) ++n;
                        else if (!strstr(err, "busy") && err[0]) _exit(2);
                    }
                    _exit((n + (attempts - n) == 10) ? 0 : 1);
                }
                kids[k] = pid;
            }
            bool kids_ok = true;
            int sum = 0;
            (void)sum;
            for (int k = 0; k < 4; ++k) {
                int st = 0;
                kids_ok = kids_ok && waitpid(kids[k], &st, 0) == kids[k] && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            }
            pchie_neml_ring r;
            pchie_neml_loaded ld;
            pchie_neml_loaded_init(&ld);
            char e[512];
            e[0] = 0;
            const bool lok = pchie_neml_load_ring(&cp, &r, e, sizeof e, &ld);
            check(kids_ok && lok && pchie_neml_ring_total(&r) > 0 && ld.records == pchie_neml_ring_total(&r) + 1,
                  "processes: 4 x 10 saves, refused-not-waited: successful writes are chained, ledger consistent");
            pchie_neml_loaded_free(&ld);
        }
#endif
        rm_rf(c.dir);
    }

    {
        char why[512];
        why[0] = 0;
        char tmp_scratch[PCHIE_NEML_PATH_MAX], tmp_official[PCHIE_NEML_PATH_MAX], tmp_dotdot[PCHIE_NEML_PATH_MAX],
            tmp_ok[PCHIE_NEML_PATH_MAX];
        snprintf(tmp_scratch, sizeof tmp_scratch, "/tmp/scratch-x/out");
        snprintf(tmp_official, sizeof tmp_official, "/tmp/runs/official");
        snprintf(tmp_dotdot, sizeof tmp_dotdot, "/tmp/scratch/../official");
        snprintf(tmp_ok, sizeof tmp_ok, "/tmp/Scratch-2026/visnav");
        check(pchie_neml_inject_allowed(false, false, "", why, sizeof why),
              "inject gate: not asked for, nothing to refuse (default runs unchanged)");
        check(!pchie_neml_inject_build_allowed(), "inject gate: the normal build does not allow it");
        check(!pchie_neml_inject_allowed(true, false, tmp_scratch, why, sizeof why) && strstr(why, "PCHIE_ALLOW_NEML_INJECT"),
              "inject gate: refused by a build without the option, even in a scratch folder");
        check(!pchie_neml_inject_allowed(true, true, tmp_official, why, sizeof why) && strstr(why, "scratch"),
              "inject gate: refused for an output folder that is not under scratch*");
        check(!pchie_neml_inject_allowed(true, true, tmp_dotdot, why, sizeof why),
              "inject gate: '..' out of a scratch folder is refused");
        check(pchie_neml_inject_allowed(true, true, tmp_ok, why, sizeof why),
              "inject gate: both gates passed, scratch output, allowed");
    }

    printf("[NEML] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    pchie_g4_tok_free(&tk);
    pchie_gguf_free(&gf);
    run_free(&base);
    run_free(&rec);
    return g_fail ? 1 : 0;
}

/* pet_engine_setup tests: the playground hands the Glimmer adapter only what the person
 * gave, plus the pet's defaults; it names no engine flag or flag-bearing path. The engine
 * is never run; the command line is read back with pchie_glimmer_process_argv.
 *   - flag parsing (value flags without a value are not consumed);
 *   - the original engine gets exactly its old arguments whatever else was asked;
 *   - the live engine at the pet's defaults: resident, prompt room, twin, prefix KV path,
 *     and NO --no-gpu, --no-spec or --mirror on its command line;
 *   - --no-spec / --no-gpu / --mirror reach the command line only when given;
 *   - --bare leaves the adapter exactly as init left it;
 *   - the hemisphere modes: --hemi-mode parsing, the unnamed defaults resolving to the
 *     mode the historical command lines always ran, and a named mode overriding the
 *     twin switch with the disagreement recorded and described, never silent.
 * Co-implementation: JD and Master Chief. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "pchie_c/pet_engine_setup.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[ENGINE-SETUP] %-78s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static bool has(const char **argv, int n, const char *s) {
    for (int i = 0; i < n; ++i)
        if (!strcmp(argv[i], s)) return true;
    return false;
}
static void setup(pchie_glimmer_process *l, pchie_glimmer_process *r, const char *engine) {
    pchie_err err;
    memset(&err, 0, sizeof err);
    pchie_glimmer_process_init(l, engine, "ckpt", NULL, "left", 8, 16, 4, &err);
    pchie_glimmer_process_init(r, engine, "ckpt", NULL, "right", 8, 16, 4, &err);
    snprintf(l->pack, sizeof l->pack, "%s", "pack.nq2");
    snprintf(r->pack, sizeof r->pack, "%s", "pack.nq2");
}

int main(void) {
    const char *argv_[24];
    char bufs[3][16];
    static pchie_glimmer_process L, R;

    /* ---- parsing ---- */
    {
        char *av[] = {"x", "--spec", "6", "--no-gpu", "--mirror", "m.nq2", "--bare", "--kv"};
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        int i = 1;
        bool a = pchie_pet_engine_opts_parse(&o, 8, av, &i);
        check(a && i == 2 && o.spec == 6, "--spec K takes its value");
        i = 3;
        check(pchie_pet_engine_opts_parse(&o, 8, av, &i) && i == 3 && o.gpu == 0, "--no-gpu");
        i = 4;
        check(pchie_pet_engine_opts_parse(&o, 8, av, &i) && i == 5 && !strcmp(o.mirror, "m.nq2"), "--mirror FILE takes its value");
        i = 6;
        check(pchie_pet_engine_opts_parse(&o, 8, av, &i) && o.bare == 1, "--bare");
        i = 7;
        check(!pchie_pet_engine_opts_parse(&o, 8, av, &i) && i == 7, "--kv with no value is not consumed");
        i = 0;
        check(!pchie_pet_engine_opts_parse(&o, 8, av, &i), "an unknown argument is not consumed");
    }

    /* ---- the original engine ---- */
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        o.spec = 0;
        o.mirror = "D:/elsewhere.nq2"; /* asked for, but the original engine takes none of it */
        pchie_pet_engine_opts_resolve(&o, "bin/nq2_glimmer_infer.exe");
        setup(&L, &R, "bin/nq2_glimmer_infer.exe");
        pchie_pet_engine_apply(&o, &L, &R, "self");
        const int n = pchie_glimmer_process_argv(&L, argv_, bufs);
        check(o.legacy && n == 7 && !has(argv_, n, "--no-spec") && !has(argv_, n, "--no-gpu") && !has(argv_, n, "--mirror") &&
                  !has(argv_, n, "--kv"),
              "original engine: exactly --ckpt --pack --threads, whatever else was asked");
        check(!L.resident && L.kv[0] == '\0' && R.twin == &L, "original engine: not resident, no KV file (the twin still applies, as in pchie_pet)");
    }

    /* ---- the live engine at the pet's defaults ---- */
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        pchie_pet_engine_opts_resolve(&o, "somewhere/else/nq2_glimmer_live.exe");
        setup(&L, &R, "somewhere/else/nq2_glimmer_live.exe");
        pchie_pet_engine_apply(&o, &L, &R, "selfdir");
        const int n = pchie_glimmer_process_argv(&L, argv_, bufs);
        check(!o.legacy && L.resident && R.resident && L.prompt_room == 2000, "live engine: resident, prompt room for a long chat");
        check(!strcmp(L.kv, "selfdir/kv-left.bin") && R.kv[0] == '\0', "live engine: the left prefix KV lives in the self folder");
        check(R.twin == &L && L.twin == NULL, "live engine: the right hemisphere takes the left's reading");
        check(!strcmp(argv_[0], "somewhere/else/nq2_glimmer_live.exe"), "the engine path is the one given, not one of ours");
        check(!has(argv_, n, "--no-gpu") && !has(argv_, n, "--no-spec") && !has(argv_, n, "--mirror"),
              "live engine defaults: no --no-gpu, --no-spec or --mirror on its command line");
        check(L.on_piece == NULL, "streaming is the caller's callback, not set here");
    }

    /* ---- switches reach the command line only when given ---- */
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        o.spec = 0;
        o.gpu = 0;
        o.mirror = "mirror/pack.nq2";
        o.kv = "my/kv.bin";
        o.resident = 0;
        pchie_pet_engine_opts_resolve(&o, "e/nq2_glimmer_live.exe");
        setup(&L, &R, "e/nq2_glimmer_live.exe");
        pchie_pet_engine_apply(&o, &L, &R, "selfdir");
        const int n = pchie_glimmer_process_argv(&L, argv_, bufs);
        check(has(argv_, n, "--no-spec") && has(argv_, n, "--no-gpu") && has(argv_, n, "--mirror") && has(argv_, n, "--kv"),
              "given switches reach the command line (--no-spec, --no-gpu, --mirror, --kv)");
        check(!L.resident && !strcmp(L.kv, "my/kv.bin"), "--one-shot and an explicit --kv are honoured");
        check(R.kv[0] == '\0', "the right adapter never gets a KV file");
    }

    /* ---- bare ---- */
    {
        pchie_glimmer_process base;
        setup(&base, &R, "e/nq2_glimmer_live.exe");
        const int nb = pchie_glimmer_process_argv(&base, argv_, bufs);
        const char *copy[24];
        for (int i = 0; i < nb; ++i) copy[i] = argv_[i];
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        o.bare = 1;
        pchie_pet_engine_opts_resolve(&o, "e/nq2_glimmer_live.exe");
        setup(&L, &R, "e/nq2_glimmer_live.exe");
        pchie_pet_engine_apply(&o, &L, &R, "selfdir");
        const int n = pchie_glimmer_process_argv(&L, argv_, bufs);
        bool same = n == nb;
        for (int i = 0; same && i < n; ++i) same = !strcmp(argv_[i], copy[i]);
        check(same && !L.resident && L.kv[0] == '\0' && R.twin == NULL, "--bare: the adapter is exactly as init left it");
    }

    /* ---- the hemisphere modes (Gizmo's naming, Dec 9, 2026) ---- */
    {
        char *av[] = {"x", "--hemi-mode", "independent", "--hemi-mode", "bogus", "--hemi-mode"};
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        int i = 1;
        check(pchie_pet_engine_opts_parse(&o, 6, av, &i) && i == 2 && o.mode == PCHIE_PET_HEMI_MODE_INDEPENDENT,
              "--hemi-mode NAME takes its value");
        i = 3;
        check(!pchie_pet_engine_opts_parse(&o, 6, av, &i) && i == 3 && o.mode == PCHIE_PET_HEMI_MODE_INDEPENDENT,
              "--hemi-mode with an unknown name is not consumed and changes nothing");
        i = 5;
        check(!pchie_pet_engine_opts_parse(&o, 6, av, &i) && i == 5, "--hemi-mode with no value is not consumed");
    }
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        pchie_pet_engine_opts_resolve(&o, "e/nq2_glimmer_live.exe");
        check(o.mode == PCHIE_PET_HEMI_MODE_TWIN && o.twin == 1 && !o.mode_conflict,
              "unnamed, the historical defaults resolve to twin");
    }
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        o.twin = 0; /* --right-own-read */
        pchie_pet_engine_opts_resolve(&o, "e/nq2_glimmer_live.exe");
        check(o.mode == PCHIE_PET_HEMI_MODE_INDEPENDENT && o.twin == 0, "unnamed, --right-own-read resolves to independent");
    }
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        o.mode = PCHIE_PET_HEMI_MODE_TWIN;
        o.twin = 0; /* --right-own-read, contradicting the named mode */
        pchie_pet_engine_opts_resolve(&o, "e/nq2_glimmer_live.exe");
        check(o.mode == PCHIE_PET_HEMI_MODE_TWIN && o.twin == 1 && o.mode_conflict == 1,
              "a named twin overrides --right-own-read, and the disagreement is recorded");
        char *txt = NULL;
        size_t cap = 0;
        FILE *ms = open_memstream(&txt, &cap);
        pchie_pet_engine_describe(&o, ms);
        fclose(ms);
        check(txt && strstr(txt, "hemisphere mode twin") && strstr(txt, "overrode the twin switch"),
              "describe names the mode and prints the override note");
        free(txt);
    }
    {
        pchie_pet_engine_opts o;
        pchie_pet_engine_opts_init(&o);
        o.mode = PCHIE_PET_HEMI_MODE_RECOMBINANT;
        pchie_pet_engine_opts_resolve(&o, "e/nq2_glimmer_live.exe");
        check(o.twin == 0, "recombinant settles the twin switch off: each hemisphere reads for itself");
        pchie_pet_hemi_mode m;
        check(pchie_pet_hemi_mode_from_name("recombinant", &m) && m == PCHIE_PET_HEMI_MODE_RECOMBINANT &&
                  !pchie_pet_hemi_mode_from_name("unspecified", &m) && !pchie_pet_hemi_mode_from_name("twins", &m),
              "mode names round-trip; unspecified is not a selectable name");
    }

    printf("[ENGINE-SETUP] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
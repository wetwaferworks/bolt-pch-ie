/* Bolt PCHIE (C port) - the engine switches a live Tensor Pets tool hands to the Glimmer
 * adapter, in one place.
 *
 * The playground does not build engine command lines and names no engine flag or flag-
 * bearing path: it only sets fields on pchie_glimmer_process (glimmer_process.h), and the
 * adapter turns those into the engine's arguments (see pchie_glimmer_process_argv). A switch
 * the person did not give is NOT sent as a number of its own: it takes the pet's current
 * default below, which mirrors tools/pchie_pet.c (resident engine, GPU on, drafts K=4,
 * right hemisphere takes the left's reading, prefix KV in the self folder, streaming). If
 * those defaults move in pchie_pet.c, they move here too. --bare skips all of it and leaves
 * the adapter exactly as pchie_glimmer_process_init left it, so the engine's own defaults
 * apply and nothing is passed that was not asked for.
 *
 * Flags parsed (the same spellings pchie_pet uses): --mirror FILE, --kv FILE, --spec K,
 * --no-spec, --no-gpu, --one-shot, --right-own-read, --no-stream, --no-kv, --bare.
 * The verify-cache flags (--verify-cache FILE, --reverify) are parsed here too, but acting
 * on them is the caller's job (the cache lives in tools/pet_verify_cache.h).
 * Co-implementation: JD and Master Chief. MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef PCHIE_C_PET_ENGINE_SETUP_H
#define PCHIE_C_PET_ENGINE_SETUP_H
#include "pchie_c/glimmer_process.h"
#include <stdbool.h>
#include <stdio.h>

typedef struct {
    /* -1 = not given on the command line */
    int resident, gpu, spec, twin, stream, prefix_kv;
    int bare;      /* 1: touch nothing */
    int reverify;  /* 1: ignore the verify cache */
    int legacy;    /* set by resolve: the original engine, which takes none of the switches */
    const char *mirror, *kv, *verify_cache;
} pchie_pet_engine_opts;

void pchie_pet_engine_opts_init(pchie_pet_engine_opts *o);
/* If argv[*i] is one of the flags above, consume it (and its value, advancing *i) and
 * return true; otherwise return false and leave *i alone. A flag that needs a value and
 * has none is not consumed. */
bool pchie_pet_engine_opts_parse(pchie_pet_engine_opts *o, int argc, char **argv, int *i);
/* Resolve the unset switches to the pet's defaults, and the original engine
 * (a path containing "nq2_glimmer_infer") to everything off, as pchie_pet does. */
void pchie_pet_engine_opts_resolve(pchie_pet_engine_opts *o, const char *engine);
/* Set the adapters (left, right) from resolved options. self_dir (may be NULL) is where
 * the prefix KV file goes. Nothing is set when o->bare. */
void pchie_pet_engine_apply(const pchie_pet_engine_opts *o, pchie_glimmer_process *left, pchie_glimmer_process *right,
                            const char *self_dir);
/* One line saying what was resolved, for a log. */
void pchie_pet_engine_describe(const pchie_pet_engine_opts *o, FILE *f);
#endif
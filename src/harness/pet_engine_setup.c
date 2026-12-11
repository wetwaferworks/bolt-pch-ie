/* Bolt PCHIE (C port) - see pchie_c/pet_engine_setup.h.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/pet_engine_setup.h"
#include <stdlib.h>
#include <string.h>

const char *pchie_pet_hemi_mode_name(pchie_pet_hemi_mode m) {
    switch (m) {
    case PCHIE_PET_HEMI_MODE_UNSPEC: return "unspecified";
    case PCHIE_PET_HEMI_MODE_STUB: return "stub";
    case PCHIE_PET_HEMI_MODE_TWIN: return "twin";
    case PCHIE_PET_HEMI_MODE_INDEPENDENT: return "independent";
    case PCHIE_PET_HEMI_MODE_RECOMBINANT: return "recombinant";
    }
    return "unknown";
}

bool pchie_pet_hemi_mode_from_name(const char *s, pchie_pet_hemi_mode *out) {
    if (!s || !out) return false;
    for (int m = PCHIE_PET_HEMI_MODE_STUB; m <= PCHIE_PET_HEMI_MODE_RECOMBINANT; ++m)
        if (!strcmp(s, pchie_pet_hemi_mode_name((pchie_pet_hemi_mode)m))) {
            *out = (pchie_pet_hemi_mode)m;
            return true;
        }
    return false;
}

void pchie_pet_engine_opts_init(pchie_pet_engine_opts *o) {
    memset(o, 0, sizeof *o);
    o->resident = o->gpu = o->spec = o->twin = o->stream = o->prefix_kv = -1;
    o->mode = PCHIE_PET_HEMI_MODE_UNSPEC;
}

bool pchie_pet_engine_opts_parse(pchie_pet_engine_opts *o, int argc, char **argv, int *i) {
    const char *a = argv[*i];
    const char *v = *i + 1 < argc ? argv[*i + 1] : NULL;
    if (!strcmp(a, "--mirror") && v) o->mirror = argv[++*i];
    else if (!strcmp(a, "--kv") && v) o->kv = argv[++*i];
    else if (!strcmp(a, "--verify-cache") && v) o->verify_cache = argv[++*i];
    else if (!strcmp(a, "--spec") && v) o->spec = atoi(argv[++*i]);
    else if (!strcmp(a, "--no-spec")) o->spec = 0;
    else if (!strcmp(a, "--no-gpu")) o->gpu = 0;
    else if (!strcmp(a, "--one-shot")) o->resident = 0;
    else if (!strcmp(a, "--reverify")) o->reverify = 1;
    else if (!strcmp(a, "--right-own-read")) o->twin = 0;
    else if (!strcmp(a, "--hemi-mode") && v) {
        pchie_pet_hemi_mode m;
        if (!pchie_pet_hemi_mode_from_name(v, &m)) return false; /* an unknown name is not consumed */
        o->mode = (int)m;
        ++*i;
    }
    else if (!strcmp(a, "--no-stream")) o->stream = 0;
    else if (!strcmp(a, "--no-kv")) o->prefix_kv = 0;
    else if (!strcmp(a, "--bare")) o->bare = 1;
    else return false;
    return true;
}

void pchie_pet_engine_opts_resolve(pchie_pet_engine_opts *o, const char *engine) {
    const bool twin_given = o->twin >= 0;
    const bool mode_given = o->mode != PCHIE_PET_HEMI_MODE_UNSPEC;
    /* The pet's current defaults (mirrors tools/pchie_pet.c). */
    if (o->resident < 0) o->resident = 1;
    if (o->gpu < 0) o->gpu = 1;
    if (o->spec < 0) o->spec = 4;
    if (o->twin < 0) o->twin = 1;
    if (o->stream < 0) o->stream = 1;
    if (o->prefix_kv < 0) o->prefix_kv = 1;
    /* The hemisphere mode. Unnamed, it is derived from the twin switch, so the historical
     * command lines resolve to the mode they always ran: twin, or independent with
     * --right-own-read. Named, it settles the twin switch (twin shares the reading;
     * independent and recombinant each read separately; stub names the interpreters and
     * settles nothing). A disagreement with an explicit twin switch is recorded in
     * mode_conflict and printed by describe: the mode wins, but never silently. */
    if (!mode_given) {
        o->mode = o->twin ? PCHIE_PET_HEMI_MODE_TWIN : PCHIE_PET_HEMI_MODE_INDEPENDENT;
    } else if (o->mode == PCHIE_PET_HEMI_MODE_TWIN || o->mode == PCHIE_PET_HEMI_MODE_INDEPENDENT ||
               o->mode == PCHIE_PET_HEMI_MODE_RECOMBINANT) {
        const int want_twin = o->mode == PCHIE_PET_HEMI_MODE_TWIN ? 1 : 0;
        if (twin_given && o->twin != want_twin) o->mode_conflict = 1;
        o->twin = want_twin;
    }
    if (engine && strstr(engine, "nq2_glimmer_infer")) {
        o->legacy = 1;
        o->resident = 0;
        o->gpu = 0;
        o->spec = 0;
        o->stream = 0;
        o->prefix_kv = 0;
    }
}

void pchie_pet_engine_apply(const pchie_pet_engine_opts *o, pchie_glimmer_process *left, pchie_glimmer_process *right,
                            const char *self_dir) {
    if (o->bare) return;
    const bool original = o->legacy != 0; /* the original engine is left with exactly its old arguments */
    pchie_glimmer_process *both[2] = {left, right};
    for (int k = 0; k < 2 && !original; ++k) {
        both[k]->resident = o->resident != 0;
        if (o->resident || !o->gpu) both[k]->gpu = o->gpu ? -1 : 0;
        if (o->resident || o->spec != 4) both[k]->spec = o->spec;
        if (o->resident) both[k]->prompt_room = 2000;
        if (o->mirror) snprintf(both[k]->mirror, sizeof both[k]->mirror, "%s", o->mirror);
    }
    /* As in pchie_pet: the KV file is for the live engine only; the twin applies to both. */
    if (original) {
    } else if (o->kv) snprintf(left->kv, sizeof left->kv, "%s", o->kv);
    else if (o->prefix_kv && self_dir && *self_dir) snprintf(left->kv, sizeof left->kv, "%s/kv-left.bin", self_dir);
    if (o->twin) right->twin = left;
}

void pchie_pet_engine_describe(const pchie_pet_engine_opts *o, FILE *f) {
    if (o->bare) {
        fprintf(f, "engine setup: bare (nothing passed beyond the adapter's own defaults)\n");
        return;
    }
    fprintf(f, "engine setup: %s, gpu %s, drafts %s, hemisphere mode %s, right hemisphere %s, prefix KV %s, streaming %s%s%s%s\n",
            o->resident ? "resident engine" : "one run per reply", o->gpu ? "on" : "off", o->spec ? "on" : "off",
            pchie_pet_hemi_mode_name((pchie_pet_hemi_mode)o->mode),
            o->twin ? "takes the left's reading" : "reads for itself", o->prefix_kv || o->kv ? "on" : "off",
            o->stream && o->resident ? "on" : "off", o->mirror ? ", mirror given" : "", o->reverify ? ", reverify" : "",
            o->mode_conflict ? ", note: --hemi-mode overrode the twin switch" : "");
}
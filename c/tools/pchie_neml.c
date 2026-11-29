/* Bolt PCHIE (C port) - pchie_neml: look at Little Nemo's episodic memory ledger.
 * Port of tools/pchie_neml.cpp (7227c05).
 *   pchie_neml --status            where the ledger is, the switches, and the receipts in it
 *   pchie_neml --block [--cap N]   the [SYSTEM: EPISODIC MEMORY LEDGER] block the chat interface will use
 *   pchie_neml --priors            the earned priors text
 *   pchie_neml --verify [--expect SEQ:SHA]...
 *   pchie_neml --repair-tail       cut a torn last line
 * --neml DIR reads another ledger folder. Only --repair-tail writes, and only a torn last line.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include "pchie_c/gemma4.h"
#include "pchie_c/gguf.h"
#include "pchie_c/neml.h"
#include "pchie_c/nemo_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int is_hex64(const char *s, size_t n) {
    if (n != 64) return 0;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static int file_exists(const char *p) { return p && p[0] && access(p, F_OK) == 0; }

static void print_note(const char *s, size_t n) {
    size_t k = 0;
    while (k < n && s[k]) ++k;
    fwrite(s, 1, k, stdout);
}

static int verify(const pchie_neml_config *c, char **expects, int n_expects) {
    uint64_t *seqs = malloc((size_t)n_expects * sizeof *seqs);
    const char **shas = malloc((size_t)n_expects * sizeof *shas);
    for (int i = 0; i < n_expects; ++i) {
        const char *e = expects[i];
        const char *colon = strchr(e, ':');
        char *end = NULL;
        const unsigned long long seq = !colon ? 0 : strtoull(e, &end, 10);
        if (!colon || colon == e || end != colon || e[0] == '-' || !is_hex64(colon + 1, strlen(colon + 1))) {
            fprintf(stderr, "--expect takes SEQ:SHA (64 lowercase hex), got %s\n", e);
            free(seqs);
            free(shas);
            return 2;
        }
        seqs[i] = (uint64_t)seq;
        shas[i] = colon + 1;
    }
    int bad = 0;
    pchie_neml_save_file files[2];
    pchie_neml_ring_save(c, &files[0]);
    pchie_neml_chat_save(c, &files[1]);
    const char *lock_names[2] = {"nemo_episodic.lock", "nemo_chat_notes.lock"};
    char dir[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, dir, sizeof dir);
    for (int i = 0; i < 2; ++i) {
        if (!file_exists(files[i].file) && !file_exists(files[i].journal)) {
            printf("%s: none yet\n", files[i].file);
            continue;
        }
        pchie_neml_writer lock;
        pchie_neml_writer_init(&lock);
        if (!pchie_neml_writer_acquire(&lock, dir, lock_names[i])) {
            printf("%s: %s\n", files[i].file, PCHIE_NEML_BUSY);
            ++bad;
            continue;
        }
        pchie_neml_loaded ld;
        pchie_neml_loaded_init(&ld);
        char why[PCHIE_NEML_WHY_MAX];
        why[0] = 0;
        if (!pchie_neml_load_checked(&files[i], &ld, why, sizeof why)) {
            printf("REFUSED %s\n", why);
            ++bad;
            pchie_neml_loaded_free(&ld);
            pchie_neml_writer_release(&lock);
            continue;
        }
        if (!ld.has_journal)
            printf("%s: OK, no journal yet (it starts with the next save)\n", files[i].file);
        else
            printf("%s: OK, %llu journal records, last %llu:%s%s\n", files[i].file, (unsigned long long)ld.records,
                   (unsigned long long)(ld.records - 1), ld.head,
                   ld.pending ? " (one record still to be written to the file; the next save does it)" : "");
        if (i == 0) {
            for (int p = 0; p < n_expects; ++p) {
                if (seqs[p] >= ld.n_line_sha) {
                    printf("REFUSED journal record %llu is missing\n", (unsigned long long)seqs[p]);
                    ++bad;
                } else if (strcmp(ld.line_sha[seqs[p]], shas[p]) != 0) {
                    printf("REFUSED journal record %llu is %s, expected %s\n", (unsigned long long)seqs[p],
                           ld.line_sha[seqs[p]], shas[p]);
                    ++bad;
                } else
                    printf("journal record %llu matches\n", (unsigned long long)seqs[p]);
            }
        }
        pchie_neml_loaded_free(&ld);
        pchie_neml_writer_release(&lock);
    }
    free(seqs);
    free(shas);
    return bad ? 1 : 0;
}

static int repair_tail(const pchie_neml_config *c) {
    int bad = 0, done = 0;
    pchie_neml_save_file files[2];
    pchie_neml_ring_save(c, &files[0]);
    pchie_neml_chat_save(c, &files[1]);
    const char *lock_names[2] = {"nemo_episodic.lock", "nemo_chat_notes.lock"};
    char dir[PCHIE_NEML_PATH_MAX];
    pchie_neml_resolved_dir(c, dir, sizeof dir);
    for (int i = 0; i < 2; ++i) {
        if (!file_exists(files[i].journal)) continue;
        pchie_neml_writer lock;
        pchie_neml_writer_init(&lock);
        if (!pchie_neml_writer_acquire(&lock, dir, lock_names[i])) {
            printf("%s: %s\n", files[i].journal, PCHIE_NEML_BUSY);
            ++bad;
            continue;
        }
        pchie_neml_loaded ld;
        pchie_neml_loaded_init(&ld);
        char why[PCHIE_NEML_WHY_MAX];
        why[0] = 0;
        if (pchie_neml_load_checked(&files[i], &ld, why, sizeof why)) {
            printf("%s: OK, nothing to repair\n", files[i].journal);
            pchie_neml_loaded_free(&ld);
            pchie_neml_writer_release(&lock);
            continue;
        }
        pchie_neml_loaded_free(&ld);
        size_t removed = 0;
        char backup[PCHIE_NEML_PATH_MAX];
        backup[0] = 0;
        if (!pchie_neml_journal_repair_tail(&files[i], &removed, backup, sizeof backup, why, sizeof why)) {
            printf("NOT REPAIRED %s\n", why);
            ++bad;
            pchie_neml_writer_release(&lock);
            continue;
        }
        printf("%s: cut %zu bytes of a torn last line; the whole journal was copied to %s first\n", files[i].journal,
               removed, backup);
        ++done;
        pchie_neml_loaded_init(&ld);
        if (!pchie_neml_load_checked(&files[i], &ld, why, sizeof why)) {
            printf("STILL REFUSED %s\n", why);
            ++bad;
        }
        pchie_neml_loaded_free(&ld);
        pchie_neml_writer_release(&lock);
    }
    if (!bad && !done) printf("nothing to repair\n");
    return bad ? 1 : 0;
}

static size_t ntok_cb(void *ctx, const char *s, size_t n) {
    pchie_g4_tokenizer *tk = ctx;
    pchie_ids ids;
    pchie_ids_init(&ids);
    const int ok = pchie_g4_tok_encode(tk, s, n, true, &ids);
    const size_t sz = ok ? ids.n : 0;
    pchie_ids_free(&ids);
    return sz;
}

int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    const char *mode = NULL;
    size_t cap = 384;
    char **expects = NULL;
    int n_expects = 0, cap_expects = 0;
    for (int i = 1; i < argc; ++i) {
        const char *k = argv[i];
        const int n = pchie_neml_parse_flag(argc, argv, i, pchie_neml_process_config());
        if (n != 0) {
            if (n < 0) {
                fprintf(stderr, "bad value for %s\n", k);
                free(expects);
                return 2;
            }
            i += n - 1;
        } else if (!strcmp(k, "--status") || !strcmp(k, "--block") || !strcmp(k, "--priors") || !strcmp(k, "--verify") ||
                   !strcmp(k, "--repair-tail")) {
            mode = k;
        } else if (!strcmp(k, "--cap") && i + 1 < argc) {
            cap = (size_t)atoi(argv[++i]);
        } else if (!strcmp(k, "--expect") && i + 1 < argc) {
            if (n_expects == cap_expects) {
                cap_expects = cap_expects ? cap_expects * 2 : 4;
                expects = realloc(expects, (size_t)cap_expects * sizeof *expects);
            }
            expects[n_expects++] = argv[++i];
        } else {
            mode = NULL;
            break;
        }
    }
    if (!mode) {
        fprintf(stderr, "usage: pchie_neml --status | --block [--cap N] | --priors | --verify [--expect SEQ:SHA]... | --repair-tail   [--neml DIR]\n");
        free(expects);
        return 2;
    }
    if (n_expects && strcmp(mode, "--verify") != 0) {
        fprintf(stderr, "--expect goes with --verify\n");
        free(expects);
        return 2;
    }
    const pchie_neml_config *c = pchie_neml_process_config();
    if (strcmp(mode, "--verify") == 0) {
        const int rc = verify(c, expects, n_expects);
        free(expects);
        return rc;
    }
    free(expects);
    if (strcmp(mode, "--repair-tail") == 0) return repair_tail(c);

    pchie_neml_snapshot s;
    memset(&s, 0, sizeof s);
    pchie_neml_snapshot_take(&s, c);
    if (!s.ok) {
        char path[PCHIE_NEML_PATH_MAX];
        pchie_neml_ring_path(c, path, sizeof path);
        fprintf(stderr, "ledger %s refused: %s\n", path, s.why ? s.why : "");
        return 1;
    }
    if (strcmp(mode, "--status") == 0) {
        char path[PCHIE_NEML_PATH_MAX];
        pchie_neml_ring_path(c, path, sizeof path);
        printf("ledger: %s\n", path);
        printf("recording: %s   memory prior: %s   chat write-back: %s\n", c->record ? "on" : "off",
               c->memory_prior ? "on" : "off", c->chat_writeback ? "on" : "off");
        char hex[65];
        pchie_hex(s.sha256, 32, hex);
        printf("receipts: %zu in the ring, %llu written in all; snapshot sha256 %s\n", s.n_runs,
               (unsigned long long)s.lifetime, hex);
        for (size_t i = 0; i < s.n_runs; ++i) {
            const pchie_neml_receipt *r = &s.runs[i];
            printf("  #%u %s %s %ux%u seed %u steps=%u forks=%u dead_ends=%u ", r->run_id, r->exit_reached ? "EXIT" : "MISS",
                   pchie_neml_path_name(r->path_kind), r->maze_w, r->maze_h, r->maze_seed, r->total_steps,
                   r->mcts_forks_triggered, r->dead_ends_hit);
            print_note(r->note, sizeof r->note);
            fputc('\n', stdout);
        }
        return 0;
    }
    if (strcmp(mode, "--priors") == 0) {
        pchie_neml_priors p = pchie_neml_priors_of(s.runs, s.n_runs);
        pchie_buf out;
        pchie_buf_init(&out);
        (void)pchie_neml_priors_text(&p, &out);
        fwrite(out.data, 1, out.len, stdout);
        pchie_buf_free(&out);
        return 0;
    }

    char mpath[4096];
    pchie_err err;
    pchie_err_clear(&err);
    pchie_gguf gf;
    pchie_gguf_init(&gf);
    pchie_g4_tokenizer tk;
    pchie_g4_tok_init(&tk);
    if (!pchie_resolve_model_path(mpath, sizeof mpath, &err) || !pchie_gguf_open(&gf, mpath, &err) ||
        !pchie_g4_tok_load(&tk, &gf, &err)) {
        fprintf(stderr, "need Little Nemo's tokenizer for the token cap: %s\n", err.msg);
        pchie_g4_tok_free(&tk);
        pchie_gguf_free(&gf);
        return 1;
    }
    size_t nt = 0;
    char berr[PCHIE_NEML_WHY_MAX];
    berr[0] = 0;
    pchie_buf blk;
    pchie_buf_init(&blk);
    if (!pchie_neml_memory_block(c, ntok_cb, &tk, cap, &blk, &nt, berr, sizeof berr) || berr[0]) {
        fprintf(stderr, "memory refused: %s\n", berr);
        pchie_buf_free(&blk);
        pchie_g4_tok_free(&tk);
        pchie_gguf_free(&gf);
        return 1;
    }
    fwrite(blk.data, 1, blk.len, stdout);
    fprintf(stderr, "%zu tokens (cap %zu)\n", nt, cap);
    pchie_buf_free(&blk);
    pchie_g4_tok_free(&tk);
    pchie_gguf_free(&gf);
    return 0;
}

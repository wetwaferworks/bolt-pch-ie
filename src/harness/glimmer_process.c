/* Bolt PCHIE (C port) - a hemisphere interpreter backed by NTSE's Glimmer engine.
 * See glimmer_process.h for what it does and what it refuses.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pchie_c/glimmer_process.h"
#include "pchie_c/nq2_stream.h"
#include "pchie_c/pillars.h"
#include "pchie_c/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* Glimmer's chat format (chat_template.jinja in the checkpoint folder):
 *   <|start|>ROLE<|message|>TEXT<|eot|> ... <|start|>assistant to=user<|message|>
 * Ending the prompt with "assistant to=user" asks for the user-facing reply directly,
 * so a short exchange does not spend minutes on the model's private reasoning channel. */
enum {
    GL_BOS = 200000,
    GL_END_OF_TEXT = 200001,
    GL_EOM = 200007,
    GL_EOT = 200008,
    GL_START = 200022,
    GL_MESSAGE = 200023,
    GL_FIRST_SPECIAL = 200000
};

static double wall_seconds(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* ---- running a child process without a shell ---- */
#if defined(_WIN32)
/* Quote one argument by the rules CommandLineToArgvW and the C runtime use. */
static bool append_quoted(pchie_buf *cmd, const char *a) {
    if (*a && !strpbrk(a, " \t\n\v\"")) return pchie_buf_append_str(cmd, a);
    if (!pchie_buf_append_str(cmd, "\"")) return false;
    for (const char *p = a;; ++p) {
        size_t slashes = 0;
        while (*p == '\\') {
            ++p;
            ++slashes;
        }
        if (!*p) {
            for (size_t i = 0; i < slashes * 2; ++i)
                if (!pchie_buf_append_str(cmd, "\\")) return false;
            break;
        }
        if (*p == '"') {
            for (size_t i = 0; i < slashes * 2 + 1; ++i)
                if (!pchie_buf_append_str(cmd, "\\")) return false;
        } else {
            for (size_t i = 0; i < slashes; ++i)
                if (!pchie_buf_append_str(cmd, "\\")) return false;
        }
        if (!pchie_buf_append(cmd, p, 1)) return false;
    }
    return pchie_buf_append_str(cmd, "\"");
}

int pchie_run_capture(const char *const *argv, pchie_buf *out, pchie_err *err) {
    pchie_buf cmd;
    pchie_buf_init(&cmd);
    bool ok = true;
    for (size_t i = 0; argv[i] && ok; ++i) {
        if (i) ok = pchie_buf_append_str(&cmd, " ");
        if (ok) ok = append_quoted(&cmd, argv[i]);
    }
    if (!ok || !pchie_buf_cstr(&cmd)) {
        pchie_buf_free(&cmd);
        if (err) pchie_err_set(err, "glimmer: out of memory building the command line");
        return -1;
    }
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof sa);
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        pchie_buf_free(&cmd);
        if (err) pchie_err_set(err, "glimmer: could not create the output pipe");
        return -1;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    const BOOL started = CreateProcessA(NULL, (char *)cmd.data, NULL, NULL, TRUE,
                                        BELOW_NORMAL_PRIORITY_CLASS | CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(wr);
    if (!started) {
        CloseHandle(rd);
        if (err) pchie_err_set(err, "glimmer: could not start %s (Windows error %lu)", argv[0], GetLastError());
        pchie_buf_free(&cmd);
        return -1;
    }
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(rd, chunk, sizeof chunk, &got, NULL) && got > 0) pchie_buf_append(out, chunk, got);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    pchie_buf_free(&cmd);
    return (int)code;
}
#else
int pchie_run_capture(const char *const *argv, pchie_buf *out, pchie_err *err) {
    int fds[2];
    if (pipe(fds) != 0) {
        if (err) pchie_err_set(err, "glimmer: could not create the output pipe");
        return -1;
    }
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        if (err) pchie_err_set(err, "glimmer: could not start %s", argv[0]);
        return -1;
    }
    if (pid == 0) {
        dup2(fds[1], 1);
        close(fds[0]);
        close(fds[1]);
        if (setpriority(PRIO_PROCESS, 0, 10) != 0) { /* best effort */
        }
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fds[1]);
    char chunk[4096];
    ssize_t got;
    while ((got = read(fds[0], chunk, sizeof chunk)) > 0) pchie_buf_append(out, chunk, (size_t)got);
    close(fds[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
#endif

/* ---- token ids ---- */
typedef struct {
    int *v;
    size_t n, cap;
} id_list;

static bool ids_push(id_list *l, int id) {
    if (l->n == l->cap) {
        const size_t nc = l->cap ? l->cap * 2 : 64;
        int *p = realloc(l->v, nc * sizeof *p);
        if (!p) return false;
        l->v = p;
        l->cap = nc;
    }
    l->v[l->n++] = id;
    return true;
}

/* Tokenize text with the engine's own tokenizer ("tokenize" mode), appending the ids
 * without the BOS the tokenizer adds. Any other special id in the result is refused:
 * pillar text is untrusted and must never become a control token. */
static bool tokenize_into(pchie_glimmer_process *g, const char *text, id_list *ids, pchie_err *err) {
    const char *argv[] = {g->engine, "--ckpt", g->ckpt, "tokenize", text, NULL};
    pchie_buf out;
    pchie_buf_init(&out);
    const int rc = pchie_run_capture(argv, &out, err);
    const char *s = pchie_buf_cstr(&out);
    const char *line = s ? strstr(s, "\nids (") : NULL;
    if (rc != 0 || !line) {
        if (err && rc >= 0) pchie_err_set(err, "glimmer: tokenize failed (exit %d)", rc);
        pchie_buf_free(&out);
        return false;
    }
    const char *p = strchr(line, ':');
    bool ok = p != NULL, first = true;
    if (p) ++p;
    while (ok && p && *p && *p != '\n' && *p != '\r') {
        char *e = NULL;
        const long v = strtol(p, &e, 10);
        if (e == p) break;
        p = e;
        if (first && v == GL_BOS) {
            first = false;
            continue;
        }
        first = false;
        if (v >= GL_FIRST_SPECIAL) {
            if (err) pchie_err_set(err, "glimmer: refused, pillar text tokenized to a control token (%ld)", v);
            ok = false;
            break;
        }
        ok = ids_push(ids, (int)v);
    }
    pchie_buf_free(&out);
    return ok;
}

static bool push_turn(pchie_glimmer_process *g, id_list *ids, const char *role, const char *text, pchie_err *err) {
    if (!ids_push(ids, GL_START) || !tokenize_into(g, role, ids, err) || !ids_push(ids, GL_MESSAGE)) return false;
    if (!tokenize_into(g, text, ids, err)) return false;
    return ids_push(ids, GL_EOT);
}

/* ---- the memory sample: u32be key length | key | u32be value length | value, repeated ---- */
typedef struct {
    const char *val;
    uint32_t len;
} mem_entry;

static size_t parse_sample(const uint8_t *s, size_t len, mem_entry *out, size_t cap) {
    size_t n = 0, i = 0;
    while (i + 4 <= len) {
        const uint32_t kl = (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
        i += 4;
        if (kl > len - i) break;
        i += kl;
        if (i + 4 > len) break;
        const uint32_t vl = (uint32_t)s[i] << 24 | (uint32_t)s[i + 1] << 16 | (uint32_t)s[i + 2] << 8 | s[i + 3];
        i += 4;
        if (vl > len - i) break;
        if (n < cap) {
            out[n].val = (const char *)s + i;
            out[n].len = vl;
        } else { /* keep the most recent cap entries */
            memmove(out, out + 1, (cap - 1) * sizeof *out);
            out[cap - 1].val = (const char *)s + i;
            out[cap - 1].len = vl;
        }
        if (n < cap) ++n;
        i += vl;
    }
    return n;
}

/* ---- interpreter ops ---- */
static bool gl_swap(void *self, pchie_err *err) {
    (void)err;
    pchie_glimmer_process *g = self;
    /* Every interpretation is a fresh engine process: there is no context or KV cache to
     * carry over. Counting the reset keeps the duty visible. */
    ++g->resets;
    return true;
}

static bool gl_interpret(void *self, const pchie_rec_feed *feed, pchie_rec_reading *out, pchie_err *err) {
    (void)self;
    (void)feed;
    (void)out;
    if (err) pchie_err_set(err, "glimmer: vision and text feeds are not wired to Glimmer yet (pillar samples only)");
    return false;
}

static void strip_reply(char *s) {
    char *cut = strstr(s, "<|");
    if (cut) *cut = '\0';
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == '\t')) s[--n] = '\0';
    size_t lead = 0;
    while (s[lead] == ' ' || s[lead] == '\n') ++lead;
    if (lead) memmove(s, s + lead, n - lead + 1);
}

static bool gl_interpret_sample(void *self, int pillar, const uint8_t *sample, size_t len, pchie_rec_reading *out,
                                pchie_err *err) {
    pchie_glimmer_process *g = self;
    if (pillar != PCHIE_PILLAR_MEMORY) {
        if (err) pchie_err_set(err, "glimmer: only MEMORY samples (the conversation) are interpreted so far");
        return false;
    }
    if (!g->pack[0]) {
        if (err) pchie_err_set(err, "glimmer: no pack bound (seat one with switch_hemisphere_pack first)");
        return false;
    }
    mem_entry ent[16];
    const size_t cap = g->history < 16 ? (size_t)g->history : 16;
    const size_t n = parse_sample(sample, len, ent, cap);
    if (n == 0) {
        if (err) pchie_err_set(err, "glimmer: the memory sample is empty, nothing to reply to");
        return false;
    }
    id_list ids = {0};
    bool ok = ids_push(&ids, GL_BOS) && push_turn(g, &ids, "system", g->persona, err);
    for (size_t i = 0; i < n && ok; ++i) {
        char *t = malloc((size_t)ent[i].len + 1);
        if (!t) {
            ok = false;
            break;
        }
        memcpy(t, ent[i].val, ent[i].len);
        t[ent[i].len] = '\0';
        const bool mine = strncmp(t, "pet: ", 5) == 0;
        const char *body = mine ? t + 5 : (strncmp(t, "user: ", 6) == 0 ? t + 6 : t);
        ok = push_turn(g, &ids, mine ? "assistant to=user" : "user", body, err);
        free(t);
    }
    if (ok) ok = ids_push(&ids, GL_START) && tokenize_into(g, "assistant to=user", &ids, err) && ids_push(&ids, GL_MESSAGE);
    if (ok && ids.n > 78) {
        /* The engine sizes its sequence at 80 positions plus the reply; a longer prompt
         * would leave no room to answer. */
        if (err) pchie_err_set(err, "glimmer: the chat is %zu tokens, over the engine's 78-token prompt room", ids.n);
        ok = false;
    }
    pchie_buf idstr;
    pchie_buf_init(&idstr);
    for (size_t i = 0; i < ids.n && ok; ++i) ok = pchie_buf_printf(&idstr, i ? ",%d" : "%d", ids.v[i]);
    g->last_prompt_tokens = (int)ids.n;
    free(ids.v);
    if (!ok || !pchie_buf_cstr(&idstr)) {
        pchie_buf_free(&idstr);
        return false;
    }
    char threads[16], gen[16];
    snprintf(threads, sizeof threads, "%d", g->threads);
    snprintf(gen, sizeof gen, "%d", g->max_new);
    const char *argv[] = {g->engine, "--ckpt", g->ckpt, "--pack", g->pack, "--threads", threads,
                          "--gen", gen, "runids", (const char *)idstr.data, NULL};
    pchie_buf_free(&g->last_raw);
    pchie_buf_init(&g->last_raw);
    const double t0 = wall_seconds();
    const int rc = pchie_run_capture(argv, &g->last_raw, err);
    g->last_seconds = wall_seconds() - t0;
    pchie_buf_free(&idstr);
    const char *s = pchie_buf_cstr(&g->last_raw);
    const char *pf = s ? strstr(s, "prefill: ") : NULL;
    g->last_prefill = pf ? atof(pf + 9) : 0.0;
    const char *gt = s ? strstr(s, "generated text: \"") : NULL;
    if (rc != 0 || !gt) {
        if (err && rc >= 0) pchie_err_set(err, "glimmer: the engine run failed (exit %d)", rc);
        return false;
    }
    gt += strlen("generated text: \"");
    const char *end = strrchr(gt, '"');
    if (!end || end < gt) end = gt + strlen(gt);
    char *reply = malloc((size_t)(end - gt) + 1);
    if (!reply) return false;
    memcpy(reply, gt, (size_t)(end - gt));
    reply[end - gt] = '\0';
    snprintf(g->last_stop, sizeof g->last_stop, "%s",
             strstr(s, "[eos at step") ? "eot" : (strstr(reply, "<|eom|>") ? "eom" : "cap"));
    strip_reply(reply);
    ++g->runs;
    pchie_rec_reading_free(out);
    pchie_rec_reading_init(out);
    ok = pchie_buf_append_str(&out->text, reply);
    free(reply);
    if (!ok) return false;
    pchie_sha256(out->text.data, out->text.len, out->digest);
    return true;
}

static const char *gl_name(const void *self) { return ((const pchie_glimmer_process *)self)->label; }

static void gl_destroy(void *self) {
    pchie_glimmer_process *g = self;
    pchie_buf_free(&g->last_raw);
    pchie_buf_init(&g->last_raw);
}

static bool gl_load_pack(void *self, const char *pack_path, pchie_err *err) {
    pchie_glimmer_process *g = self;
    if (!pack_path || strlen(pack_path) >= sizeof g->pack) {
        if (err) pchie_err_set(err, "glimmer: pack path missing or too long");
        return false;
    }
    FILE *f = fopen(pack_path, "rb");
    if (!f) {
        if (err) pchie_err_set(err, "glimmer: cannot open pack %s", pack_path);
        return false;
    }
    fclose(f);
    /* The Tensor Pets rule (JD, Dec 6, 2026): this adapter runs on Glimmer U8 packs only.
     * A U4 pack lets one pack dominate the weights from the first load. The header says
     * the width, so the check costs nothing and happens before any pack is bound. */
    pchie_nq2_pack *hdr = NULL;
    if (!pchie_nq2_open(pack_path, &hdr, err)) return false;
    const int bits = pchie_nq2_bits(hdr);
    pchie_nq2_close(hdr);
    if (bits != 8) {
        if (err)
            pchie_err_set(err, "glimmer: refusing %s: it is a U%d pack, and the Tensor Pets seat takes Glimmer U8 packs only "
                               "(a U4 pack lets one pack dominate the weights from the first load)",
                          pack_path, bits);
        return false;
    }
    snprintf(g->pack, sizeof g->pack, "%s", pack_path);
    ++g->resets; /* the P5 duty: a rebind starts with a clean context */
    return true;
}

static const pchie_rec_interp_ops glimmer_ops = {gl_swap, gl_interpret, gl_interpret_sample, gl_name, gl_destroy,
                                                 gl_load_pack};

bool pchie_glimmer_process_init(pchie_glimmer_process *g, const char *engine, const char *ckpt, const char *persona,
                                const char *label, int threads, int max_new, int history, pchie_err *err) {
    if (!g || !engine || !ckpt || strlen(engine) >= sizeof g->engine || strlen(ckpt) >= sizeof g->ckpt) {
        if (err) pchie_err_set(err, "glimmer: engine and checkpoint paths are required");
        return false;
    }
    memset(g, 0, sizeof *g);
    snprintf(g->engine, sizeof g->engine, "%s", engine);
    snprintf(g->ckpt, sizeof g->ckpt, "%s", ckpt);
    snprintf(g->persona, sizeof g->persona, "%s", persona ? persona : "You are a helpful AI assistant.");
    snprintf(g->label, sizeof g->label, "%s", label ? label : "glimmer");
    g->threads = threads > 0 ? threads : 4;
    g->max_new = max_new > 0 ? max_new : 16;
    g->history = history > 0 ? history : 4;
    pchie_buf_init(&g->last_raw);
    return true;
}

pchie_rec_interpreter pchie_glimmer_process_interpreter(pchie_glimmer_process *g) {
    pchie_rec_interpreter it;
    it.ops = &glimmer_ops;
    it.self = g;
    return it;
}

void pchie_glimmer_process_free(pchie_glimmer_process *g) {
    if (g) gl_destroy(g);
}
/* Acceptance gate 3 (Gizmo review, section 7): JOURNAL TAMPERING.
 * "Modify payloads, descriptions, sequence numbers and trailing data."
 *
 * A real journal is written by a live session, then edited on disk class by class, and
 * each edited copy is handed to the public verifier (pchie_pet_journal_verify_file).
 * The gate's standard: every class of modification is caught. The verifier recomputes
 * the chain from each record's kind and payload and checks each line's stated head, so
 * payload and head edits fail. But the JSONL line also carries "seq", "event" and
 * "what" fields that the verifier never reads (Gizmo H3): on current code those edits
 * pass, and junk appended to the last line passes with them.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works.
 * B13 re-execution (Dec 11, 2026): this battery is Gizmo's N4 battery of Dec 9,
 * carried into bolt unchanged in its checks; it is run here as a new execution
 * under disposition items B13/B14 (the Dec 9 verdict stands as history). */
#include "gate_support.h"
#include <stdarg.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[GATE3] %-76s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
static void evidence(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("[GATE3]   evidence: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

#define WORK "gate3-work"
static const char *PACK = WORK "/pack.nq2";
static const char *JOURNAL = WORK "/journal.jsonl";

/* Verify one file; true when the verifier ACCEPTS it. */
static bool accepted(const char *path) {
    uint8_t h[32];
    size_t n = 0;
    pchie_err err;
    pchie_err_clear(&err);
    return pchie_pet_journal_verify_file(path, h, &n, &err);
}
static bool write_variant(const char *name, const char *data, size_t n) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s", WORK, name);
    return gs_write_all(p, data, n);
}
static bool verify_variant(const char *name) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s", WORK, name);
    return accepted(p);
}

int main(void) {
    gs_mkdir(WORK);
    check(gs_write_pack(PACK, 8, "w.weight", 7, NULL), "synthetic U8 pack written");
    pchie_err err;
    pchie_err_clear(&err);

    /* A live session writes a real journal (in memory: no self folder needed). */
    static pchie_pet_session s;
    check(gs_open_seated(&s, PACK, &err) && pchie_pet_session_load_self(&s, NULL, NULL, &err) &&
              pchie_pet_session_turn(&s, PCHIE_IV_LEFT, "tamper target one", NULL, &err) &&
              pchie_pet_session_turn(&s, PCHIE_IV_RIGHT, "tamper target two", NULL, &err),
          "a session runs two turns");
    check(pchie_pet_session_write_journal(&s, JOURNAL, &err), "the journal is written as JSON Lines");
    const size_t records = pchie_pet_session_shown(&s)->records;
    pchie_pet_session_close(&s);
    check(accepted(JOURNAL), "control: the untouched journal verifies");
    evidence("the journal holds %zu records", records);

    size_t n = 0;
    char *orig = gs_read_all(JOURNAL, &n);
    check(orig != NULL, "the journal bytes are read back for editing");
    if (!orig) return 1;
    char *buf = malloc(n + 4096);
    if (!buf) return 1;

    /* T1: a payload digit flips. The chain is over the payload: caught. */
    memcpy(buf, orig, n + 1);
    {
        char *p = strstr(buf, "\"payload_hex\":\"");
        bool done = false;
        if (p && p[15] && p[15] != '"') {
            p[15] = p[15] == '0' ? '1' : '0';
            done = true;
        }
        check(done && write_variant("t1-payload.jsonl", buf, n) && !verify_variant("t1-payload.jsonl"),
              "T1 payload edit is caught");
    }
    /* T2: a stated head flips. Each line's head is checked against the recompute: caught. */
    memcpy(buf, orig, n + 1);
    {
        char *p = strstr(buf, "\"head\":\"");
        bool done = false;
        if (p && p[8] && p[8] != '"') {
            p[8] = p[8] == '0' ? '1' : '0';
            done = true;
        }
        check(done && write_variant("t2-head.jsonl", buf, n) && !verify_variant("t2-head.jsonl"), "T2 head edit is caught");
    }
    /* T3: the human-readable description ("what") changes. The verifier never reads it. */
    memcpy(buf, orig, n + 1);
    {
        char *p = strstr(buf, "\"what\":\"");
        bool done = false;
        if (p) {
            char *q = p + 8;
            while (*q && *q != '"' && !done) {
                if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z')) {
                    *q = *q == 'a' ? 'b' : 'a';
                    done = true;
                }
                ++q;
            }
        }
        const bool acc = done && write_variant("t3-what.jsonl", buf, n) && verify_variant("t3-what.jsonl");
        evidence("T3 description edit %s", acc ? "was ACCEPTED by the verifier" : "was rejected");
        check(done && !acc, "T3 description (what) edit is caught");
    }
    /* T4: the event name changes. Also display text the verifier never reads. */
    memcpy(buf, orig, n + 1);
    {
        char *p = strstr(buf, "\"event\":\"");
        bool done = false;
        if (p) {
            char *q = p + 9;
            if (*q && *q != '"') {
                *q = *q == 'a' ? 'b' : 'a';
                done = true;
            }
        }
        const bool acc = done && write_variant("t4-event.jsonl", buf, n) && verify_variant("t4-event.jsonl");
        evidence("T4 event-name edit %s", acc ? "was ACCEPTED by the verifier" : "was rejected");
        check(done && !acc, "T4 event-name edit is caught");
    }
    /* T5: a sequence number changes. The verifier recomputes order from the lines
     * themselves and never compares the stated seq. */
    memcpy(buf, orig, n + 1);
    {
        char *p = strstr(buf, "\"seq\":");
        bool done = false;
        if (p) {
            char *q = p + 6;
            if (*q >= '0' && *q <= '9') {
                *q = *q == '9' ? '8' : '9';
                done = true;
            }
        }
        const bool acc = done && write_variant("t5-seq.jsonl", buf, n) && verify_variant("t5-seq.jsonl");
        evidence("T5 sequence-number edit %s", acc ? "was ACCEPTED by the verifier" : "was rejected");
        check(done && !acc, "T5 sequence-number edit is caught");
    }
    /* T6a: a garbage line is appended after the last record. Not a record: caught. */
    memcpy(buf, orig, n + 1);
    {
        const size_t m = n + strlen("trailing garbage\n");
        memcpy(buf + n, "trailing garbage\n", strlen("trailing garbage\n") + 1);
        check(write_variant("t6a-trailing-line.jsonl", buf, m) && !verify_variant("t6a-trailing-line.jsonl"),
              "T6a appended garbage line is caught");
    }
    /* T6b: junk is appended to the last line itself, after its closing brace. The line
     * still parses field by field, so nothing notices. */
    {
        bool done = false;
        if (n > 1 && orig[n - 1] == '\n') {
            memcpy(buf, orig, n - 1); /* the journal without its final newline */
            memcpy(buf + n - 1, " xyz\n", 6);
            done = write_variant("t6b-trailing-junk.jsonl", buf, n + 4);
        }
        const bool acc = done && verify_variant("t6b-trailing-junk.jsonl");
        evidence("T6b same-line trailing junk %s", acc ? "was ACCEPTED by the verifier" : "was rejected");
        check(done && !acc, "T6b junk appended to the last line is caught");
    }
    /* T6c: the last line is duplicated. The extra record cannot reach its stated head
     * from the running chain: caught. */
    memcpy(buf, orig, n + 1);
    {
        bool done = false;
        if (n > 1 && buf[n - 1] == '\n') {
            const char *start = buf + n - 1;
            while (start > buf && start[-1] != '\n') --start;
            const size_t ll = (size_t)(buf + n - start);
            memcpy(buf + n, start, ll);
            buf[n + ll] = '\0';
            done = write_variant("t6c-duplicate.jsonl", buf, n + ll);
        }
        check(done && !verify_variant("t6c-duplicate.jsonl"), "T6c duplicated last line is caught");
    }
    /* T7: a middle line is deleted. The chain breaks at the next stated head: caught. */
    memcpy(buf, orig, n + 1);
    {
        bool done = false;
        char *l2 = strchr(buf, '\n');
        char *l3 = l2 ? strchr(l2 + 1, '\n') : NULL;
        if (l2 && l3) {
            memmove(l2 + 1, l3 + 1, strlen(l3 + 1) + 1);
            done = true;
        }
        const size_t m = strlen(buf);
        check(done && write_variant("t7-deleted-line.jsonl", buf, m) && !verify_variant("t7-deleted-line.jsonl"),
              "T7 deleted middle line is caught");
    }

    free(buf);
    free(orig);
    printf("[GATE3] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}

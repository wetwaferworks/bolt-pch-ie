/* The runtime GGUF reader checks every tensor's byte extent against the file, and refuses a
 * tensor whose ggml type it does not know (its size could not be checked). Code review M7,
 * Dec 7, 2026. Each case writes a one-tensor GGUF v3 file and opens it. */
#include "pchie_c/gguf.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int g_fail = 0;
static void check(bool ok, const char *what) { printf("[GGUF-TYPES] %-72s %s\n", what, ok ? "PASS" : "FAIL"); if (!ok) ++g_fail; }

static void put_u32(FILE *f, uint32_t v) { for (int i = 0; i < 4; ++i) fputc((int)((v >> (8 * i)) & 0xff), f); }
static void put_u64(FILE *f, uint64_t v) { for (int i = 0; i < 8; ++i) fputc((int)((v >> (8 * i)) & 0xff), f); }

/* One tensor named "t" with one dimension of n elements, of the given type, followed by
 * data_bytes bytes of data at the default 32-byte alignment. */
static bool write_one(const char *path, uint32_t type, uint64_t n, uint64_t data_bytes) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fwrite("GGUF", 1, 4, f);
    put_u32(f, 3);
    put_u64(f, 1); /* tensors */
    put_u64(f, 0); /* metadata keys */
    put_u64(f, 1);
    fputc('t', f);
    put_u32(f, 1);
    put_u64(f, n);
    put_u32(f, type);
    put_u64(f, 0);
    long pos = ftell(f);
    while (pos % 32 != 0) { fputc(0, f); ++pos; }
    for (uint64_t i = 0; i < data_bytes; ++i) fputc(0, f);
    return fclose(f) == 0;
}

static bool open_one(const char *path, uint32_t type, uint64_t n, uint64_t data_bytes, pchie_err *err, uint64_t *nbytes) {
    pchie_gguf g;
    pchie_gguf_init(&g);
    pchie_err_clear(err);
    bool ok = write_one(path, type, n, data_bytes) && pchie_gguf_open(&g, path, err);
    if (ok && nbytes) *nbytes = g.n_tensors == 1 && g.tensors[0].size_known ? g.tensors[0].nbytes : 0;
    pchie_gguf_free(&g);
    remove(path);
    return ok;
}

int main(void) {
    char path[] = "gguf-types-test.gguf";
    pchie_err err;
    uint64_t nb = 0;
    check(open_one(path, 0, 32, 128, &err, &nb) && nb == 128, "an F32 tensor opens with its byte size known");
    check(!open_one(path, 99, 32, 128, &err, NULL) && strstr(err.msg, "unknown ggml type 99"),
          "a tensor of an unknown ggml type is refused with a plain message");
    nb = 0;
    check(open_one(path, 35, 256, 66, &err, &nb) && nb == 66, "a TQ2_0 tensor opens with its byte size known");
    check(!open_one(path, 35, 256, 10, &err, NULL) && strstr(err.msg, "past the end"),
          "a TQ2_0 tensor that runs past the end of the file is refused");
    nb = 0;
    check(open_one(path, 23, 256, 136, &err, &nb) && nb == 136, "an IQ4_XS tensor opens with its byte size known");
    printf("[GGUF-TYPES] %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}

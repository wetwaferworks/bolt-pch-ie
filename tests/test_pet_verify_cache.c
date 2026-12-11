/* Verify cache on a fresh self (Data's correctness grade, Dec 6, 2026: on a fresh self the first
 * sitting wrote no pack-verified.txt, because the self folder did not exist yet, so the second
 * sitting verified in full again).
 *   1. Writing the cache into a self folder that does not exist yet creates the folder and the file.
 *   2. The next sitting reads it back: every field equal, the file hash equal, marked as the cache
 *      (how = 2), so that sitting reuses it instead of streaming and verifying the pack again.
 *   3. A damaged cache file is not used. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "../tools/pet_verify_cache.h"
#include <stdlib.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("[VCACHE] %-78s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) ++g_fail;
}
int main(void) {
    char dir[512], file[600];
    const char *tmp = getenv("TEMP"); if (!tmp) tmp = getenv("TMPDIR"); if (!tmp) tmp = "/tmp";
    snprintf(dir, sizeof dir, "%s/pchie-vcache-test-%ld", tmp, (long)time(NULL));
    snprintf(file, sizeof file, "%s/pack-verified.txt", dir);
    FILE *probe = fopen(file, "rb"); check(probe == NULL, "the self folder is fresh (no cache file yet)"); if (probe) fclose(probe);
    pchie_pack_verify_memo m; memset(&m, 0, sizeof m);
    snprintf(m.path, sizeof m.path, "%s", "C:/models-fast/glimmer30b-u8.nq2");
    m.file_bytes = 28290000000ull; m.mtime_ns = 1765000000123456700ull; m.generation = 0x1234abcd5678ef90ull; m.total_bytes = 28280000000ull;
    m.tensors = 418; m.bits = 8; for (int i = 0; i < 32; ++i) { m.digest[i] = (uint8_t)(i * 7 + 1); m.body_digest[i] = (uint8_t)(i * 11 + 3); }
    const char *fhex = "c4c96ac6000102030405060708090a0b0c0d0e0f101112131415161718191a1b";
    check(cache_write(file, &m, fhex), "sitting 1 on a fresh self: the cache is written (folder created)");
    pchie_pack_verify_memo r; uint8_t fsha[32]; char when[64];
    bool got = cache_read(file, &r, fsha, when, sizeof when);
    check(got, "sitting 2: the cache is read back");
    check(got && !strcmp(r.path, m.path) && r.file_bytes == m.file_bytes && r.mtime_ns == m.mtime_ns && r.generation == m.generation &&
          r.total_bytes == m.total_bytes && r.tensors == m.tensors && r.bits == m.bits && !memcmp(r.digest, m.digest, 32) &&
          !memcmp(r.body_digest, m.body_digest, 32),
          "sitting 2: path, size, mtime, generation, bytes, tensors, bits, identity and body digest all equal");
    uint8_t want[32]; cache_hex(fhex, want, 32);
    check(got && !memcmp(fsha, want, 32) && r.valid && r.how == 2, "sitting 2: the file hash is reused and the memo is marked as the cache");
    check(got && when[0] != '\0' && strstr(r.where, when) == NULL && strstr(r.where, "local time") == NULL,
          "sitting 2: the sealed 'where' text names the cache but carries no date (the date is display only)");
    /* Code review M1 (Dec 7, 2026): a path too long for the memo is not cut short into a key. */
    {
        pchie_pack_verify_memo longp = m;
        check(cache_write(file, &longp, fhex), "a cache is written for the long-path check");
        FILE *lf = fopen(file, "wb");
        if (lf) {
            fputs("Tensor Pets verify cache\npath ", lf);
            for (int i = 0; i < 1100; ++i) fputc('a', lf);
            fprintf(lf, "\nfile_bytes 1\nmtime_ns 1\ngeneration 1\ntensor_bytes 1\ntensors 1\nbits 8\nidentity %s\nfile_sha256 %s\nverified now\n",
                    fhex, fhex);
            fclose(lf);
        }
        check(!cache_read(file, &r, fsha, when, sizeof when), "a cache whose path is longer than the memo holds is not used");
    }
    FILE *f = fopen(file, "wb"); if (f) { fputs("path x\nfile_bytes 1\n", f); fclose(f); }
    check(!cache_read(file, &r, fsha, when, sizeof when), "a damaged cache file is not used");
    remove(file);
    printf("test_pet_verify_cache: %s\n", g_fail ? "FAIL" : "all passed");
    return g_fail ? 1 : 0;
}
/* Writes a small deterministic safetensors model for NanoQuant factor parity tests:
 * F32, BF16 and F16 linear weights plus tensors the tool must skip. Usage: make_nq_fixture FILE */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
typedef struct t {
    const char *name, *dtype;
    int rows, cols;
} t;
static const t kT[] = {{"model.layers.0.mlp.up_proj.weight", "F32", 48, 128},
                       {"model.layers.0.self_attn.o_proj.weight", "BF16", 40, 256},
                       {"model.layers.1.mlp.down_proj.weight", "F16", 160, 128},
                       {"model.embed_tokens.weight", "F32", 16, 8},
                       {"model.layers.0.input_layernorm.weight", "F32", 1, 64},
                       {"model.layers.1.mixer.conv1d.weight", "F32", 8, 4}};
#define NT (sizeof kT / sizeof kT[0])
static uint64_t s = 12345;
static float next(void) {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return (float)((int)(s >> 41) % 2001 - 1000) / 777.0f;
}
static uint16_t f16(float f) { /* round to nearest even, normal range only */
    uint32_t x;
    memcpy(&x, &f, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int e = (int)((x >> 23) & 255) - 127 + 15;
    uint32_t m = x & 0x7fffffu;
    if (e <= 0) return (uint16_t)sign;
    uint32_t h = sign | ((uint32_t)e << 10) | (m >> 13);
    const uint32_t rest = m & 0x1fffu;
    if (rest > 0x1000u || (rest == 0x1000u && (h & 1u))) ++h;
    return (uint16_t)h;
}
static uint16_t bf16(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    x += 0x7fffu + ((x >> 16) & 1u);
    return (uint16_t)(x >> 16);
}
void pchie_utf8_args(int *argc, char ***argv); /* pchie_c/common.h: UTF-8 arguments on Windows */
int main(int argc, char **argv) {
    pchie_utf8_args(&argc, &argv);
    if (argc != 2) {
        fprintf(stderr, "usage: make_nq_fixture FILE\n");
        return 2;
    }
    char hdr[4096];
    size_t n = 0;
    uint64_t off = 0;
    n += (size_t)snprintf(hdr + n, sizeof hdr - n, "{");
    for (size_t i = 0; i < NT; ++i) {
        const int es = strcmp(kT[i].dtype, "F32") ? 2 : 4;
        const uint64_t bytes = (uint64_t)kT[i].rows * (uint64_t)kT[i].cols * (uint64_t)es;
        if (kT[i].rows == 1)
            n += (size_t)snprintf(hdr + n, sizeof hdr - n,
                                  "%s\"%s\":{\"dtype\":\"%s\",\"shape\":[%d],\"data_offsets\":[%llu,%llu]}",
                                  i ? "," : "", kT[i].name, kT[i].dtype, kT[i].cols, (unsigned long long)off,
                                  (unsigned long long)(off + bytes));
        else
            n += (size_t)snprintf(hdr + n, sizeof hdr - n,
                                  "%s\"%s\":{\"dtype\":\"%s\",\"shape\":[%d,%d],\"data_offsets\":[%llu,%llu]}",
                                  i ? "," : "", kT[i].name, kT[i].dtype, kT[i].rows, kT[i].cols,
                                  (unsigned long long)off, (unsigned long long)(off + bytes));
        off += bytes;
    }
    n += (size_t)snprintf(hdr + n, sizeof hdr - n, "}");
    while (n % 8)
        hdr[n++] = ' ';
    FILE *f = fopen(argv[1], "wb");
    if (!f) return 1;
    const uint64_t hl = n;
    for (int i = 0; i < 8; ++i)
        fputc((int)((hl >> (8 * i)) & 255), f);
    fwrite(hdr, 1, n, f);
    for (size_t i = 0; i < NT; ++i)
        for (int k = 0; k < kT[i].rows * kT[i].cols; ++k) {
            const float v = next();
            if (!strcmp(kT[i].dtype, "F32"))
                fwrite(&v, 4, 1, f);
            else {
                const uint16_t h = strcmp(kT[i].dtype, "F16") ? bf16(v) : f16(v);
                fwrite(&h, 2, 1, f);
            }
        }
    return fclose(f) == 0 ? 0 : 1;
}

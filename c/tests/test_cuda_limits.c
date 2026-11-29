/* Port of pchie_cuda_limits_test.cpp: CUDA backend shape limits, checked on the host (no GPU needed). */
#include "pchie_c/cuda_limits.h"
#include "pchie_c/g4_kernels.h"
#include <stdio.h>
#include <string.h>
static int passes = 0, fails = 0;
static void check(bool ok, const char *name) { printf("[CUDALIM] %-92s %s\n", name, ok ? "PASS" : "FAIL"); ok ? ++passes : ++fails; }
static bool ok_(uint32_t t, uint64_t a, uint64_t b) { return pchie_cuda_matvec_shape_why(t, a, b) == NULL; }
static pchie_g4_config cfg(int dm, int dff, int dple, int nh, int nkv, int hg, int hs) {
    pchie_g4_config c; memset(&c, 0, sizeof c);
    c.d_model = dm; c.d_ff = dff; c.d_ple = dple; c.n_head = nh; c.n_head_kv = nkv; c.hd_global = hg; c.hd_swa = hs;
    return c;
}
int main(void) {
    printf("[CUDALIM] CUDA matvec shape limits (host-only)\n");
    const char *why;
    check(ok_(8, 4096, 32), "Q8_0 ne0 4096 (128 blocks) is accepted");
    why = pchie_cuda_matvec_shape_why(8, 4128, 32);
    check(why != NULL && *why, "Q8_0 ne0 4128 (129 blocks) is refused with a reason");
    check(!ok_(8, 8192, 32), "Q8_0 ne0 8192 is refused");
    check(!ok_(8, 10240, 2560), "Q8_0 ffn_down of an E4B model (ne0 10240) is refused");
    check(ok_(12, 10240, 2560), "Q4_K ne0 10240 (the shipped model's widest row) is accepted");
    check(ok_(14, 32768, 8), "Q6_K ne0 32768 (128 blocks) is accepted");
    check(!ok_(12, 33024, 8), "Q4_K ne0 33024 (129 blocks) is refused");
    check(!ok_(14, 65536, 8), "Q6_K ne0 65536 is refused");
    check(!ok_(12, 300, 8), "Q4_K row that is not a whole number of blocks is refused");
    check(ok_(30, 32, 32), "BF16 ne0 32 is accepted");
    check(!ok_(30, 12, 32), "BF16 ne0 12 (not a multiple of 8) is refused");
    check(!ok_(0, 32, 32), "F32 weight is refused (no CUDA matvec for it)");
    check(!ok_(8, 0, 32), "ne0 0 is refused");
    check(!ok_(8, 32, 0), "ne1 0 is refused");
    {
        pchie_g4_config c = cfg(32, 32, 32, 2, 1, 32, 64);
        const pchie_cuda_scratch_dims d = pchie_cuda_scratch_dims_of(&c);
        check(d.head_dim == 64, "scratch head size is max(hd_global, hd_swa) when the sliding head is wider");
        check(d.q_floats == 128 && d.kv_floats == 64, "q/att and k/v scratch hold n_head and n_head_kv sliding heads");
        check(d.act_width == 128, "activation width covers attn_output's input (n_head x head size) when wider than d_ff");
    }
    {
        pchie_g4_config c = cfg(2560, 1024, 4096, 8, 2, 512, 256);
        const pchie_cuda_scratch_dims d = pchie_cuda_scratch_dims_of(&c);
        check(d.act_width == 4096, "activation width covers d_model and d_ple when they are wider than d_ff");
        check(d.xq_bytes >= sizeof(pchie_block_q8_0) * (4096 / 32) && d.xq_bytes >= sizeof(pchie_block_q8_k) * (4096 / PCHIE_QK_K), "quantised scratch holds the widest row in both Q8_0 and Q8_K form");
    }
    {
        pchie_g4_config c = cfg(2560, 10240, 256, 8, 2, 512, 256);
        const pchie_cuda_scratch_dims d = pchie_cuda_scratch_dims_of(&c);
        check(d.q_floats == (size_t)(8 * 512) && d.kv_floats == (size_t)(2 * 512) && d.act_width == 10240, "E4B shapes give the same scratch sizes as before");
    }
    printf("[CUDALIM] %d PASS / %d FAIL\n", passes, fails);
    return fails ? 1 : 0;
}

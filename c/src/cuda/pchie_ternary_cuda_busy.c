/* Bolt PCHIE (C port) - the ternary CUDA fit's one-caller-at-a-time flag as a C11 atomic (the original kept it as a
 * std::atomic<int> inside the .cu). A second caller while a fit runs is refused, never blocked: one compare-exchange,
 * no lock. Linked only into CUDA builds.
 * Original implementation: Cortana; architecture: Jaydee Wetwork.
 */
#include <stdatomic.h>

int ternary_cuda_busy_acquire(void);
void ternary_cuda_busy_release(void);

static atomic_int g_busy;

int ternary_cuda_busy_acquire(void) {
    int expect = 0;
    return atomic_compare_exchange_strong(&g_busy, &expect, 1) ? 1 : 0;
}

void ternary_cuda_busy_release(void) { atomic_store(&g_busy, 0); }

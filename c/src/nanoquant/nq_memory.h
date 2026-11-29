/* Per-call C11 scratch ownership with an allocation failure landing pad. */
#ifndef PCHIE_NQ_MEMORY_H
#define PCHIE_NQ_MEMORY_H
#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
typedef struct nq_node { struct nq_node *next; } nq_node;
typedef struct nq_memory { nq_node *head; jmp_buf failure; } nq_memory;
static void *nq_alloc(nq_memory *m, size_t n, size_t size) {
    if (n && size > (SIZE_MAX - sizeof(nq_node))/n) longjmp(m->failure, 1);
    nq_node *p = calloc(1, sizeof *p + n*size);
    if (!p) longjmp(m->failure, 1);
    p->next = m->head; m->head = p;
    return p+1;
}
static void nq_release(nq_memory *m, nq_node *mark) {
    while (m->head != mark) { nq_node *p=m->head; m->head=p->next; free(p); }
}
#endif

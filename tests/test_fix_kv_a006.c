/* Fix fixture A-006: pchie_vtree_append_child must return PCHIE_INVALID_ID when
 * parent >= t->n_nodes, before any indexing. Before the fix, parent == n_nodes on a
 * one-node tree was accepted and a new node was appended (wrong result, with
 * out-of-range reads of t->nodes[parent] behind it). */
#include "pchie_c/spine.h"
#include <stdio.h>

int main(void)
{
	pchie_vtree t = {0};
	pchie_vtree_init(&t);
	if(!pchie_vtree_init_root(&t, 0, 1, 42))
	{
		printf("FAIL root setup\n");
		return 1;
	}
	const uint32_t parent = (uint32_t)t.n_nodes; /* one past the only node */
	const uint32_t id = pchie_vtree_append_child(&t, parent, 0, 1, 7, 43, 0);
	const int ok = (id == PCHIE_INVALID_ID) && (t.n_nodes == 1);
	printf("%s A-006 (returned %u, n_nodes %zu)\n", ok ? "PASS" : "FAIL", id, t.n_nodes);
	pchie_vtree_free(&t);
	return ok ? 0 : 1;
}

/*
 * Routine for finding loops in graphs, reusable across multiple puzzles.
 * C++20 implementation in include/puzzles/findloop.hpp; this translation
 * unit provides the extern "C" ABI bridge declared in puzzles.h.
 */

#include "puzzles/findloop.hpp"
#include "puzzles.h"

struct findloopstate {
    puzzles::LoopFinder impl;
    explicit findloopstate(int nvertices) : impl(nvertices) {}
};

extern "C" {

struct findloopstate *findloop_new_state(int nvertices)
{
    return new findloopstate(nvertices);
}

void findloop_free_state(struct findloopstate *state)
{
    delete state;
}

bool findloop_is_loop_edge(struct findloopstate *pv, int u, int v)
{
    return pv->impl.is_loop_edge(u, v);
}

bool findloop_is_bridge(
    struct findloopstate *pv, int u, int v, int *u_vertices, int *v_vertices)
{
    return pv->impl.is_bridge(u, v, u_vertices, v_vertices);
}

bool findloop_run(struct findloopstate *pv, int nvertices,
                  neighbour_fn_t neighbour, void *ctx)
{
    return pv->impl.run(nvertices, [neighbour, ctx](int vertex) {
        return neighbour(vertex, ctx);
    });
}

} // extern "C"

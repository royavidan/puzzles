#ifndef PUZZLES_FINDLOOP_HPP
#define PUZZLES_FINDLOOP_HPP

#include <algorithm>
#include <vector>

namespace puzzles {

/*
 * Tarjan's bridge-finding algorithm (iterative DFS using an embedded
 * doubly-linked list) for finding loop edges and bridges in graphs.
 */
class LoopFinder {
public:
    explicit LoopFinder(int nvertices = 0)
        : nodes_(nvertices > 0 ? static_cast<std::size_t>(nvertices) : 0) {}

    void resize(int nvertices) {
        nodes_.resize(nvertices > 0 ? static_cast<std::size_t>(nvertices) : 0);
    }

    int size() const noexcept { return static_cast<int>(nodes_.size()); }

    /*
     * Run loop/bridge finding on a graph with `nvertices` vertices.
     * `neighbour(int vertex)` follows the findloop callback semantics:
     *   vertex >= 0 -> return first neighbour of `vertex`, or < 0 if none.
     *   vertex <  0 -> return next neighbour of the previous vertex, or < 0.
     * Returns true if any loop was found.
     */
    template <typename NeighbourFn>
    bool run(int nvertices, NeighbourFn &&neighbour) {
        if (nvertices <= 0)
            return false;
        if (static_cast<int>(nodes_.size()) < nvertices)
            nodes_.resize(static_cast<std::size_t>(nvertices));

        auto &pv = nodes_;
        bool any_loop = false;

        for (int u = 0; u < nvertices; ++u) {
            pv[u].depth = -1;
            pv[u].shallowest_reachable = nvertices;
            pv[u].subtree_size = 1;
            pv[u].parent = -1;
            pv[u].component_root = u;
            pv[u].prev = u - 1;
            pv[u].next = (u == nvertices - 1) ? -1 : u + 1;
        }

        int v = 0;
        while (v != -1) {
            int u = v;
            if (pv[u].depth < 0) {
                /* First visit (on the way down the search) */
                if (pv[u].parent < 0) {
                    pv[u].depth = 0;
                    pv[u].component_root = u;
                } else {
                    pv[u].depth = pv[pv[u].parent].depth + 1;
                    pv[u].component_root = pv[pv[u].parent].component_root;
                }

                /* Schedule visits to neighbours, then return here */
                v = u;
                for (int w = neighbour(u); w >= 0; w = neighbour(-1)) {
                    if (w == pv[u].parent)
                        continue;
                    if (pv[w].depth < 0) {
                        pv[w].parent = u;
                        /* Remove neighbour from linked list */
                        if (pv[w].prev >= 0)
                            pv[pv[w].prev].next = pv[w].next;
                        if (pv[w].next >= 0)
                            pv[pv[w].next].prev = pv[w].prev;
                        /* Insert before v */
                        pv[w].prev = pv[v].prev;
                        pv[w].next = v;
                        if (pv[v].prev >= 0)
                            pv[pv[v].prev].next = w;
                        pv[v].prev = w;
                        /* Visit w next */
                        v = w;
                    } else {
                        pv[u].shallowest_reachable =
                            std::min(pv[u].shallowest_reachable, pv[w].depth);
                        any_loop = true;
                    }
                }
            } else {
                /* Second visit (on the way back up) */
                if (pv[u].parent >= 0) {
                    int p = pv[u].parent;
                    pv[p].subtree_size += pv[u].subtree_size;
                    pv[p].shallowest_reachable =
                        std::min(pv[p].shallowest_reachable,
                                 pv[u].shallowest_reachable);
                }
                v = pv[u].next;
            }
        }

        return any_loop;
    }

    bool is_loop_edge(int u, int v) const noexcept {
        if (nodes_[u].parent == v &&
            nodes_[u].shallowest_reachable >= nodes_[u].depth)
            return false;
        if (nodes_[v].parent == u &&
            nodes_[v].shallowest_reachable >= nodes_[v].depth)
            return false;
        return true;
    }

    bool is_bridge(int u, int v,
                   int *u_vertices = nullptr,
                   int *v_vertices = nullptr) const noexcept {
        return is_bridge_oneway(u, v, u_vertices, v_vertices) ||
               is_bridge_oneway(v, u, v_vertices, u_vertices);
    }

private:
    struct Node {
        int depth = -1;
        int shallowest_reachable = 0;
        int subtree_size = 1;
        int parent = -1;
        int component_root = 0;
        int prev = -1;
        int next = -1;
    };

    bool is_bridge_oneway(int u, int v,
                          int *u_vertices, int *v_vertices) const noexcept {
        if (nodes_[u].parent != v)
            return false;
        if (nodes_[u].shallowest_reachable < nodes_[u].depth)
            return false;
        if (u_vertices)
            *u_vertices = nodes_[u].subtree_size;
        if (v_vertices) {
            int r = nodes_[u].component_root;
            *v_vertices = nodes_[r].subtree_size - nodes_[u].subtree_size;
        }
        return true;
    }

    std::vector<Node> nodes_;
};

} // namespace puzzles

#endif // PUZZLES_FINDLOOP_HPP
